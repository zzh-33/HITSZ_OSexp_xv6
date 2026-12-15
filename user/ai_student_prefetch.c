#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#include "ai_student_impl.h"

// 每个 worker 是独立进程。fork 后子进程用自己的 data 作读盘缓冲区，
// 父进程只通过回复管道填充同一地址上的私有副本。
static struct {
  struct ai_session *owner;
  int pid;
  int send;
  int receive;
  int request;
  enum { EMPTY, PENDING, READY, BROKEN } phase;
  char data[AI_KV_FILE_BYTES];
} slot;

static int
read_all(int fd, void *buf, int left)
{
  char *p = buf;
  while(left > 0) {
    int n = read(fd, p, left);
    if(n <= 0)
      return -1;
    p += n;
    left -= n;
  }
  return 0;
}

static int
write_all(int fd, const void *buf, int left)
{
  const char *p = buf;
  while(left > 0) {
    int n = write(fd, p, left);
    if(n <= 0)
      return -1;
    p += n;
    left -= n;
  }
  return 0;
}

static int
serve(struct ai_session *session, int commands, int replies)
{
  char name[AI_STREAM_NAME_LEN];
  ai_student_kv_name(name, session->worker);
  int fd = open(name, O_RDONLY);
  if(fd < 0)
    return -1;

  int request, status = -1;
  for(int next = 0; ; next++) {
    if(read_all(commands, &request, sizeof(request)) < 0)
      break;
    if(request == -1) {
      status = 0;
      break;
    }
    if(request != next || next >= session->requests ||
       read_all(fd, slot.data, sizeof(slot.data)) < 0 ||
       write_all(replies, &request, sizeof(request)) < 0 ||
       write_all(replies, slot.data, sizeof(slot.data)) < 0)
      break;
  }
  close(fd);
  return status;
}

int
ai_student_prefetch_begin(struct ai_session *session)
{
  int commands[2], replies[2];
  if(slot.owner || pipe(commands) < 0)
    return -1;
  if(pipe(replies) < 0) {
    close(commands[0]);
    close(commands[1]);
    return -1;
  }

  int pid = fork();
  if(pid == 0) {
    close(commands[1]);
    close(replies[0]);
    int status = serve(session, commands[0], replies[1]);
    close(commands[0]);
    close(replies[1]);
    exit(status);
  }
  close(commands[0]);
  close(replies[1]);
  if(pid < 0) {
    close(commands[1]);
    close(replies[0]);
    return -1;
  }
  slot.owner = session;
  slot.pid = pid;
  slot.send = commands[1];
  slot.receive = replies[0];
  slot.phase = EMPTY;
  slot.request = 0;
  return 0;
}

int
ai_student_prefetch_next(struct ai_session *session, int request)
{
  if(slot.owner != session || slot.phase != EMPTY ||
     request != slot.request || request < 0 || request >= session->requests)
    return -1;
  // 单槽保证前一条命令已被取走，此处只发送编号，不等待文件读取。
  if(write_all(slot.send, &request, sizeof(request)) < 0) {
    slot.phase = BROKEN;
    return -1;
  }
  slot.phase = PENDING;
  return 0;
}

int
ai_student_prefetch_wait(struct ai_session *session, int request)
{
  int reply;
  if(slot.owner != session || slot.phase != PENDING || request != slot.request)
    return -1;
  if(read_all(slot.receive, &reply, sizeof(reply)) < 0 || reply != request ||
     read_all(slot.receive, slot.data, sizeof(slot.data)) < 0) {
    slot.phase = BROKEN;
    return -1;
  }
  slot.phase = READY;
  return 0;
}

int
ai_student_prefetch_restore(struct ai_session *session, int request,
                            struct kv_entry *kv, struct ai_io *io)
{
  if(slot.owner != session || slot.phase != READY || request != slot.request)
    return -1;
  memmove(kv, slot.data, sizeof(slot.data));
  io->kv_read_bytes += sizeof(slot.data);
  slot.request++;
  slot.phase = EMPTY;
  return 0;
}

void
ai_student_prefetch_end(struct ai_session *session)
{
  int stop = -1;
  if(slot.owner != session)
    return;
  if(slot.phase == EMPTY || slot.phase == READY)
    write_all(slot.send, &stop, sizeof(stop));
  // 提前退出时先关读端，唤醒可能因回复管道已满而睡眠的子进程。
  close(slot.receive);
  close(slot.send);
  if(slot.pid > 0)
    wait(0);
  memset(&slot, 0, sizeof(slot));
}
