#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#include "ai_student_impl.h"

// state[0] 由通路选择使用。顺序流只需记录阶段、描述符和下一个编号。
enum { PHASE = 1, FD, NEXT };
enum { CLOSED, IDLE, WRITING, WRITTEN, READING, PREFETCHING };

int
ai_student_kv_begin(struct ai_session *session)
{
  if(session->state[PHASE] != CLOSED ||
     session->worker < 0 || session->worker >= AI_MAX_WORKERS ||
     session->requests <= 0 || session->requests > AI_MAX_REQUESTS)
    return -1;
  session->state[PHASE] = IDLE;
  session->state[FD] = -1;
  session->state[NEXT] = 0;
  return 0;
}

int
ai_student_kv_begin_write(struct ai_session *session)
{
  char name[AI_STREAM_NAME_LEN];
  if(session->state[PHASE] != IDLE)
    return -1;
  ai_student_kv_name(name, session->worker);
  int fd = open(name, O_CREATE | O_TRUNC | O_WRONLY);
  if(fd < 0)
    return -1;
  session->state[FD] = fd;
  session->state[PHASE] = WRITING;
  return 0;
}

static int
transfer(struct ai_session *session, int phase, int request,
         struct kv_entry *kv, uint *bytes)
{
  int *state = session->state;
  // 非法编号必须在触碰文件和目标页前拒绝，合法调用仍可继续。
  if(state[PHASE] != phase || request < 0 || request >= session->requests ||
     request != state[NEXT])
    return -1;

  char *p = (char *)kv;
  int left = AI_KV_FILE_BYTES;
  while(left > 0) {
    int n = phase == WRITING ? write(state[FD], p, left)
                             : read(state[FD], p, left);
    if(n <= 0) {
      // 部分传输可能已推进偏移，不能再按记录边界重试。
      ai_student_kv_end(session);
      return -1;
    }
    p += n;
    left -= n;
  }
  *bytes += AI_KV_FILE_BYTES;
  state[NEXT]++;
  return 0;
}

int
ai_student_kv_store(struct ai_session *session, int request,
                    struct kv_entry *kv, struct ai_io *io)
{
  return transfer(session, WRITING, request, kv, &io->kv_write_bytes);
}

int
ai_student_kv_end_write(struct ai_session *session)
{
  int *state = session->state;
  if(state[PHASE] != WRITING || state[NEXT] != session->requests)
    return -1;
  if(close(state[FD]) < 0) {
    ai_student_kv_end(session);
    return -1;
  }
  state[FD] = -1;
  state[PHASE] = WRITTEN;
  return 0;
}

int
ai_student_kv_begin_read(struct ai_session *session)
{
  char name[AI_STREAM_NAME_LEN];
  if(session->state[PHASE] != WRITTEN)
    return -1;
  // 预取时由辅助进程自行打开只读文件，父进程不持有恢复 fd。
  if(session->state[0]) {
    session->state[PHASE] = PREFETCHING;
    return 0;
  }
  ai_student_kv_name(name, session->worker);
  int fd = open(name, O_RDONLY);
  if(fd < 0) {
    ai_student_kv_end(session);
    return -1;
  }
  session->state[FD] = fd;
  session->state[NEXT] = 0;
  session->state[PHASE] = READING;
  return 0;
}

int
ai_student_kv_restore(struct ai_session *session, int request,
                      struct kv_entry *kv, struct ai_io *io)
{
  return transfer(session, READING, request, kv, &io->kv_read_bytes);
}

void
ai_student_kv_end(struct ai_session *session)
{
  char name[AI_STREAM_NAME_LEN];
  int *state = session->state;
  if(state[PHASE] == CLOSED)
    return;
  if(state[FD] >= 0)
    close(state[FD]);
  if(state[PHASE] != IDLE) {
    ai_student_kv_name(name, session->worker);
    unlink(name);
  }
  state[FD] = -1;
  state[PHASE] = CLOSED;
}
