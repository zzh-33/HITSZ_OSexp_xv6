#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "date.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

enum { SECCOMP_SETMASK = 0, SECCOMP_MAXCHILD = 1 };

uint64 sys_seccomp_ctl(void) {
  int op;
  uint64 arg;
  struct proc *p = myproc();

  if (argint(0, &op) < 0 || argaddr(1, &arg) < 0) return -1;
  switch (op) {
    case SECCOMP_SETMASK:
      p->seccomp_mask = arg;
      return 0;
    case SECCOMP_MAXCHILD:
      p->max_children = arg;
      return 0;
    default:
      return -1;
  }
}

uint64 sys_seccomp_getlog(void) {
  uint64 buf, len;
  int n;
  struct proc *p = myproc();

  if (argaddr(0, &buf) < 0 || argaddr(1, &len) < 0) return -1;

  if (!len || copyin(p->pagetable, (char *)&n, len, sizeof(n)) < 0 || n < 0) return -1;

  if (n > p->log_count) n = p->log_count;

  if (n && (!buf || copyout(p->pagetable, buf, (char *)p->seccomp_log, n * sizeof(uint64)) < 0))
    return -1;
    
  return copyout(p->pagetable, len, (char *)&n, sizeof(n));
}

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
  int n;
  if (argaddr(0, &p) < 0) return -1;
  if (argint(1, &n) < 0) return -1;
  return wait(p, n);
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
  struct proc *np;
  printf("Save the context of the process to the memory region from address %p to %p\n", &p->context, &p->context + 1);
  printf("Current running process pid is %d and user pc is %p\n", p->pid, p->trapframe->epc);
  for (np = proc; np < &proc[NPROC]; np++) {
    acquire(&np->lock);
    if (np->state == RUNNABLE) {
      printf("Next runnable process pid is %d and user pc is %p\n", np->pid, np->trapframe->epc);
      release(&np->lock);
      break;
    }
    release(&np->lock);
  }
  yield();
  return 0;
}
