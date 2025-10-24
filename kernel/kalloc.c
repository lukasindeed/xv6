// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct kmem {
  struct spinlock lock;
  struct run *freelist;
};

struct kmem kmems[NCPU];

void
kinit()
{
  char name[16];
  for(int i = 0; i < NCPU; i++){
    // lock name must start with "kmem"
    snprintf(name, sizeof(name), "kmem%d", i);
    initlock(&kmems[i].lock, name);
    kmems[i].freelist = 0;
  }
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  // Distribute free pages across per-CPU freelists to reduce contention.
  // Use round-robin across all NCPU kmems.
  int cpu = 0;
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE){
    // Directly insert into kmems[cpu] freelist without using kfree to avoid
    // unnecessary push_off/pop_off (we are in boot single-threaded context).
    struct run *r = (struct run*)p;
    memset(p, 1, PGSIZE);
    acquire(&kmems[cpu].lock);
    r->next = kmems[cpu].freelist;
    kmems[cpu].freelist = r;
    release(&kmems[cpu].lock);
    cpu = (cpu + 1) % NCPU;
  }
}

// Free the page of physical memory pointed at by v,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  // Put freed page onto current CPU's freelist.
  push_off();
  int id = cpuid();
  acquire(&kmems[id].lock);
  r->next = kmems[id].freelist;
  kmems[id].freelist = r;
  release(&kmems[id].lock);
  pop_off();
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r = 0;

  // Prefer current CPU's freelist, then try to steal from others.
  push_off();
  int id = cpuid();

  // Try current cpu first
  acquire(&kmems[id].lock);
  if(kmems[id].freelist){
    r = kmems[id].freelist;
    kmems[id].freelist = r->next;
    release(&kmems[id].lock);
    pop_off();
    if(r)
      memset((char*)r, 5, PGSIZE);
    return (void*)r;
  }
  release(&kmems[id].lock);

  // Try steal from other cpus
  for(int i = 0; i < NCPU; i++){
    if(i == id) continue;
    acquire(&kmems[i].lock);
    if(kmems[i].freelist){
      r = kmems[i].freelist;
      kmems[i].freelist = r->next;
      release(&kmems[i].lock);
      break;
    }
    release(&kmems[i].lock);
  }
  pop_off();

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}
