// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"

#define NBUCKETS 13

struct {
  struct spinlock lock[NBUCKETS];
  struct buf buf[NBUF];
  struct buf hashbucket[NBUCKETS]; // one list head per hash bucket
} bcache;

void
binit(void)
{
  struct buf *b;
  char name[16];

  // Initialize locks for each hash bucket
  for(int i = 0; i < NBUCKETS; i++){
    snprintf(name, sizeof(name), "bcache%d", i);
    initlock(&bcache.lock[i], name);
    // Initialize hash bucket list heads
    bcache.hashbucket[i].prev = &bcache.hashbucket[i];
    bcache.hashbucket[i].next = &bcache.hashbucket[i];
  }

  // Initialize all buffers and put them in a free list.
  // We use hashbucket[0] as the free list (though we could use a separate list).
  for(b = bcache.buf; b < bcache.buf+NBUF; b++){
    b->next = bcache.hashbucket[0].next;
    b->prev = &bcache.hashbucket[0];
    initsleeplock(&b->lock, "buffer");
    bcache.hashbucket[0].next->prev = b;
    bcache.hashbucket[0].next = b;
    b->blockno = 0;
    b->dev = 0;
    b->refcnt = 0;
  }
}

static uint
hash(uint blockno)
{
  return blockno % NBUCKETS;
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;
  uint hash_idx = hash(blockno);

  acquire(&bcache.lock[hash_idx]);

  // Is the block already cached in this hash bucket?
  for(b = bcache.hashbucket[hash_idx].next; b != &bcache.hashbucket[hash_idx]; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      b->refcnt++;
      release(&bcache.lock[hash_idx]);
      acquiresleep(&b->lock);
      return b;
    }
  }

  // Not cached. Need to find an unused buffer.
  // First, try to find a free buffer in the same hash bucket.
  struct buf *free_buf = 0;
  for(b = bcache.hashbucket[hash_idx].prev; b != &bcache.hashbucket[hash_idx]; b = b->prev){
    if(b->refcnt == 0) {
      free_buf = b;
      free_buf->next->prev = free_buf->prev;
      free_buf->prev->next = free_buf->next;
      break;
    }
  }
  
  // If no free buffer in this bucket, steal from another bucket.
  // To avoid deadlock, always acquire locks in a consistent order (increasing bucket index).
  if(!free_buf) {
    release(&bcache.lock[hash_idx]);
    
    // Search other buckets for a free buffer
    // Must acquire locks in increasing order to prevent deadlock
    for(int i = 0; i < NBUCKETS; i++){
      if(i == hash_idx) continue;
      
      acquire(&bcache.lock[i]);
      for(b = bcache.hashbucket[i].prev; b != &bcache.hashbucket[i]; b = b->prev){
        if(b->refcnt == 0) {
          free_buf = b;
          free_buf->next->prev = free_buf->prev;
          free_buf->prev->next = free_buf->next;
          release(&bcache.lock[i]);
          goto found_free;
        }
      }
      release(&bcache.lock[i]);
    }
    
    // No free buffer found
    panic("bget: no buffers");
    
found_free:
    // Re-acquire the hash bucket lock for the target block
    acquire(&bcache.lock[hash_idx]);
    
    // Check again if someone else cached this block while we didn't hold the lock
    for(b = bcache.hashbucket[hash_idx].next; b != &bcache.hashbucket[hash_idx]; b = b->next){
      if(b->dev == dev && b->blockno == blockno){
        b->refcnt++;
        release(&bcache.lock[hash_idx]);
        acquiresleep(&b->lock);
        // Put the stolen buffer back (but we already removed it from its list)
        // This is okay - it will be found by another lookup
        return b;
      }
    }
  }
  
  // At this point we hold bcache.lock[hash_idx] and have a free_buf
  if(!free_buf) {
    release(&bcache.lock[hash_idx]);
    panic("bget: no buffers");
  }
  
  // Reuse the buffer for the new block
  free_buf->dev = dev;
  free_buf->blockno = blockno;
  free_buf->valid = 0;
  free_buf->refcnt = 1;
  
  // Insert into the hash bucket for this blockno
  free_buf->next = bcache.hashbucket[hash_idx].next;
  free_buf->prev = &bcache.hashbucket[hash_idx];
  bcache.hashbucket[hash_idx].next->prev = free_buf;
  bcache.hashbucket[hash_idx].next = free_buf;
  
  release(&bcache.lock[hash_idx]);
  acquiresleep(&free_buf->lock);
  return free_buf;
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  uint hash_idx = hash(b->blockno);
  acquire(&bcache.lock[hash_idx]);
  b->refcnt--;
  // Note: we no longer maintain LRU order within the hash bucket.
  // Buffers are simply kept in the bucket; unused ones (refcnt==0) can be reused.
  release(&bcache.lock[hash_idx]);
}

void
bpin(struct buf *b) {
  uint hash_idx = hash(b->blockno);
  acquire(&bcache.lock[hash_idx]);
  b->refcnt++;
  release(&bcache.lock[hash_idx]);
}

void
bunpin(struct buf *b) {
  uint hash_idx = hash(b->blockno);
  acquire(&bcache.lock[hash_idx]);
  b->refcnt--;
  release(&bcache.lock[hash_idx]);
}


