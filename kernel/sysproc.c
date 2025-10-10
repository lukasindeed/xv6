#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "date.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

uint64 sys_exit(void) {
  int n;
  if (argint(0, &n) < 0) return -1;
  exit(n);
  return 0;  // not reached
}

uint64 sys_getpid(void) { return myproc()->pid; }

uint64 sys_fork(void) { return fork(); }

uint64 sys_wait(void) {
  uint64 p;
  int nonblock;
  if (argaddr(0, &p) < 0) return -1;
  if (argint(1, &nonblock) < 0) return -1;
  return wait(p, nonblock);
}

uint64 sys_sbrk(void) {
  int addr;
  int n;

  if (argint(0, &n) < 0) return -1;
  addr = myproc()->sz;
  if (growproc(n) < 0) return -1;
  return addr;
}

uint64 sys_sleep(void) {
  int n;
  uint ticks0;

  if (argint(0, &n) < 0) return -1;
  acquire(&tickslock);
  ticks0 = ticks;
  while (ticks - ticks0 < n) {
    if (myproc()->killed) {
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64 sys_kill(void) {
  int pid;

  if (argint(0, &pid) < 0) return -1;
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64 sys_uptime(void) {
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

uint64 sys_rename(void) {
  char name[16];
  int len = argstr(0, name, MAXPATH);
  if (len < 0) {
    return -1;
  }
  struct proc *p = myproc();
  memmove(p->name, name, len);
  p->name[len] = '\0';
  return 0;
}

uint64 sys_yield(void) {
  struct proc *p = myproc();
  
  // 打印当前进程上下文保存的地址区间
  uint64 context_start = (uint64)&p->context;
  uint64 context_end = context_start + sizeof(struct context);
  printf("Save the context of the process to the memory region from address %p to %p\n", 
         (void*)context_start, (void*)context_end);
  
  // 打印用户态陷入内核态时PC的值
  printf("Current running process pid is %d and user pc is %p\n", 
         p->pid, (void*)p->trapframe->epc);
  
  // 从当前进程开始环形遍历全局进程表，找到下一个RUNNABLE进程
  struct proc *next_proc = 0;
  struct proc *start_proc = p;
  struct proc *iter = p + 1;
  
  // 环形遍历进程表
  for (int i = 0; i < NPROC; i++) {
    if (iter >= &proc[NPROC]) {
      iter = proc;  // 回到进程表开头
    }
    if (iter == start_proc) {
      break;  // 已经遍历一圈
    }
    
    acquire(&iter->lock);
    if (iter->state == RUNNABLE) {
      next_proc = iter;
      printf("Next runnable process pid is %d and user pc is %p\n", 
             next_proc->pid, (void*)next_proc->trapframe->epc);
      release(&iter->lock);
      break;
    }
    release(&iter->lock);
    iter++;
  }
  
  // 调用yield函数挂起当前进程
  yield();
  
  return 0;
}
