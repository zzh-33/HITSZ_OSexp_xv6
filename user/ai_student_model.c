#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#include "ai_student_impl.h"

struct model_cache {
  uchar valid[AI_TOTAL_SHARDS];
  char data[AI_TOTAL_SHARDS][AI_SHARD_BYTES];
};

int
ai_student_model_begin(struct ai_session *session)
{
  if(session->memory)
    return -1;
  struct model_cache *cache = malloc(sizeof(*cache));
  session->memory = cache;
  if(!cache)
    return -1;
  memset(cache->valid, 0, sizeof(cache->valid));
  return 0;
}

static int
read_shard(uint family, uint shard, char *data)
{
  char name[AI_SHARD_NAME_LEN];
  ai_shard_name(name, family, shard);
  int fd = open(name, O_RDONLY);
  if(fd < 0)
    return -1;

  int done = 0;
  while(done < AI_SHARD_BYTES) {
    int n = read(fd, data + done, AI_SHARD_BYTES - done);
    if(n <= 0)
      break;
    done += n;
  }
  if(close(fd) < 0 || done != AI_SHARD_BYTES)
    return -1;
  for(int i = 0; i < AI_SHARD_BYTES; i++)
    if((uchar)data[i] != ai_byte(family, shard, i))
      return -1;
  return 0;
}

int
ai_student_model_load(struct ai_session *session, uint family, uint shard,
                      char *block, struct ai_io *io)
{
  struct model_cache *cache = session->memory;
  uint index;
  if(!cache)
    return -1;
  if(family == AI_MODEL_FAMILY && shard < AI_MODEL_SHARDS)
    index = shard;
  else if(family == AI_EMBED_FAMILY && shard < AI_EMBED_SHARDS)
    index = AI_MODEL_SHARDS + shard;
  else
    return -1;

  // 只有完整读入且校验通过的分片才能被后续请求复用。
  if(!cache->valid[index]) {
    if(read_shard(family, shard, cache->data[index]) < 0)
      return -1;
    cache->valid[index] = 1;
    if(family == AI_MODEL_FAMILY)
      io->model_read_bytes += AI_SHARD_BYTES;
    else
      io->embed_read_bytes += AI_SHARD_BYTES;
  }
  memmove(block, cache->data[index], AI_SHARD_BYTES);
  return 0;
}

void
ai_student_model_end(struct ai_session *session)
{
  if(session->memory) {
    free(session->memory);
    session->memory = 0;
  }
}
