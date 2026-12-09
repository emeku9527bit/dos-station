/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/kernel.h>
#include <bsd/fat_replace.h>
#include <string.h>
void k_log(const struct k_hal *h, const char *s) { if (h && h->write && s) h->write(s,strlen(s)); }
void k_log_hex(const struct k_hal *h, uint64_t v) {
  char text[18]={'0','x'};const char *digits="0123456789abcdef";
  for (size_t i=0;i<16;++i) text[i+2]=digits[(v>>(60-4*i))&15];
  h->write(text,sizeof(text));
}
int k_task_add(struct k_scheduler *s, k_task_entry entry, void *context, uint32_t *id) {
  if (!s || !entry || !id || s->next_id==UINT32_MAX) return K_EINVAL;
  for (size_t i=0;i<K_MAX_TASKS;++i) if (!s->tasks[i].used) {
    s->tasks[i]=(struct k_task){.entry=entry,.context=context,.id=++s->next_id,.used=true};*id=s->next_id;return K_OK;
  }
  return K_EBUSY;
}
static struct k_task *find_task(struct k_scheduler *s,uint32_t id) {
  for (size_t i=0;i<K_MAX_TASKS;++i) {
    struct k_task *t=&s->tasks[i];
    if (t->used && t->id==id) return t;
  }
  return NULL;
}

static void clear_wait(struct k_task *t) {
  t->waiting=NULL;
  t->wait_deadline=0;
}

static void retire_task(struct k_task *t) {
  *t=(struct k_task){0};
}

int k_task_cancel(struct k_scheduler *s,uint32_t id) {
  if (!s || !id) return K_EINVAL;
  struct k_task *t=find_task(s,id);
  if (!t) return K_ENOENT;
  if (t->running) return K_EBUSY;
  retire_task(t);
  return K_OK;
}

static int event_wait(struct k_scheduler *s,uint32_t id,struct k_event *event,
                      bool timed,uint64_t deadline) {
  if (!s || !event || !id) return K_EINVAL;
  struct k_task *t=find_task(s,id);
  if (!t) return K_ENOENT;
  if (!t->running || t->waiting) return K_EINVAL;
  if (t->delivered) {
    if (t->delivered!=event) return K_EINVAL;
    int result=t->wait_result;
    t->delivered=NULL;
    t->wait_result=K_OK;
    return result;
  }
  if (event->pending) {
    event->pending=false;
    return K_OK;
  }
  if (timed && deadline<=s->now) return K_ETIMEDOUT;
  t->waiting=event;
  t->wait_deadline=deadline;
  return K_EBUSY;
}

int k_event_wait(struct k_scheduler *s,uint32_t id,struct k_event *event) {
  return event_wait(s,id,event,false,0);
}

int k_event_wait_until(struct k_scheduler *s,uint32_t id,struct k_event *event,uint64_t deadline) {
  return event_wait(s,id,event,true,deadline);
}

static void finish_wait(struct k_task *t,int result) {
  t->delivered=t->waiting;
  t->wait_result=result;
  clear_wait(t);
  t->wake_at=0;
}

int k_event_signal(struct k_scheduler *s, struct k_event *event) {
  if (!s || !event) return K_EINVAL;
  for (size_t i=0;i<K_MAX_TASKS;++i) {
    struct k_task *t=&s->tasks[i];
    if (t->used && t->waiting==event) {
      finish_wait(t,K_OK);
      return K_OK;
    }
  }
  event->pending=true;return K_OK;
}
size_t k_tasks_run(struct k_scheduler *s, uint64_t now, size_t budget) {
  if (!s || s->dispatching) return 0;
  s->dispatching=true;
  s->now=now;
  /* Resolve all due waits before callbacks can signal, even with no budget. */
  for (size_t i=0;i<K_MAX_TASKS;++i) {
    struct k_task *t=&s->tasks[i];
    if (t->used && t->waiting && t->wait_deadline && t->wait_deadline<=now)
      finish_wait(t,K_ETIMEDOUT);
  }
  size_t ran=0;
  /* At most one invocation per task in a pass, even with a very large budget. */
  for (size_t visited=0;visited<K_MAX_TASKS && ran<budget;++visited) {
    struct k_task *t=&s->tasks[s->cursor];s->cursor=(s->cursor+1)%K_MAX_TASKS;
    if (!t->used || t->waiting || t->wake_at>now) continue;
    t->running=true;uint64_t wake=now;
    enum k_task_result result=t->entry(t->context,now,&wake);t->running=false;++ran;
    if (result==K_TASK_WAIT) t->wake_at=now;
    else if (result==K_TASK_READY || result==K_TASK_SLEEP) {
      clear_wait(t);t->wake_at=result==K_TASK_SLEEP ? wake : now;
    } else retire_task(t);
  }
  s->dispatching=false;return ran;
}
static bool valid_name(const char *s) {
  if (!s || !*s) return false;
  for (size_t i=0;i<32;++i) {
    unsigned char c=(unsigned char)s[i];if (!c) return true;
    if (c<' ' || c>=127 || c=='/' || c=='\\') return false;
  }
  return false;
}
int k_file_put(struct k_vfs *v, const char *name, const void *data, size_t n) {
  if (!v || !valid_name(name) || (!data && n) || n>K_FILE_CAPACITY) return K_EINVAL;
  struct k_file *target=NULL;
  for (size_t i=0;i<K_MAX_FILES;++i) {
    if (v->files[i].used && !strcmp(v->files[i].name,name)) {target=&v->files[i];break;}
    if (!target && !v->files[i].used) target=&v->files[i];
  }
  if (!target) return K_ENOMEM;
  strcpy(target->name,name);if (n) memcpy(target->data,data,n);
  target->size=n;target->used=true;return K_OK;
}
int k_file_get(const struct k_vfs *v, const char *name, void *data, size_t capacity, size_t *n) {
  if (!v || !n || !valid_name(name) || (!data && capacity)) return K_EINVAL;
  for (size_t i=0;i<K_MAX_FILES;++i) if (v->files[i].used && !strcmp(v->files[i].name,name)) {
    *n=v->files[i].size;if (capacity<*n) return K_ERANGE;
    if (*n) memcpy(data,v->files[i].data,*n);
    return K_OK;
  }
  return K_ENOENT;
}
static bool span(const struct k_services *s, uint64_t a, uint64_t n, bool write) {
  if (s->span_count) {
    if (s->span_count>20) return false;
    for (size_t i=0;i<s->span_count;++i) {
      const struct k_caller_span *r=&s->spans[i];
      if ((!write || r->writable) && a>=r->base && a-r->base<=r->size && n<=r->size-(a-r->base)) return true;
    }
    return false;
  }
  if (a>UINTPTR_MAX || n>SIZE_MAX || a<s->caller_base) return false;
  uint64_t offset=a-s->caller_base;
  return offset<=s->caller_size && n<=s->caller_size-offset;
}
static bool caller_name(const struct k_services *s, uint64_t a) {
  for (size_t i=0;i<32;++i) {
    if (a>UINT64_MAX-i || !span(s,a+i,1,false)) return false;
    if (!((const char *)(uintptr_t)a)[i]) return i!=0;
  }
  return false;
}
static int replace_stream_call(struct k_services *s,const uint64_t a[4]) {
  struct k_fat_replace_stream *stream = s->replace_stream;
  if (!stream) return K_ENOSYS;
  if (!s->disk) return K_ENODEV;
  switch (a[0]) {
    case K_REPLACE_BEGIN:
      if (a[3]) return K_EINVAL;
      if (!a[2] || a[2] > K_FAT_REPLACE_GEOMETRY_MAX) return K_ERANGE;
      if (!caller_name(s, a[1])) return K_EFAULT;
      return k_fat_replace_begin(s->disk, stream, (const char *)(uintptr_t)a[1], (size_t)a[2]);
    case K_REPLACE_APPEND:
      if (!a[2] || a[2] > K_FAT_REPLACE_CHUNK_MAX || a[3] > UINT32_MAX) return K_EINVAL;
      if (!span(s, a[1], a[2], false)) return K_EFAULT;
      return k_fat_replace_append(stream, (uint32_t)a[3], (const void *)(uintptr_t)a[1], (size_t)a[2]);
    case K_REPLACE_COMMIT: case K_REPLACE_ABORT:
      if (a[1] || a[2] || a[3]) return K_EINVAL;
      return a[0] == K_REPLACE_COMMIT ? k_fat_replace_commit(stream) : k_fat_replace_abort(stream);
    default:
      return K_EINVAL;
  }
}
static bool run_separator(char byte) {
  return byte==' ' || byte=='\t';
}

static int shell_run(struct k_services *s,const uint64_t a[4],bool arguments) {
  _Static_assert(K_RUN_TEXT_BYTES<=UINT8_MAX && K_RUN_MAX_ARGS<=UINT8_MAX,"RUN snapshot bounds");
  if (!s->interactive) return K_ENOSYS;
  if (a[3] || s->pending_run.count || (!arguments && (a[1] || a[2])) ||
      (arguments && (!a[1] || !a[2]))) return K_EINVAL;
  if (a[2]>K_RUN_MAX_TAIL) return K_ERANGE;
  if (!caller_name(s,a[0])) return K_EFAULT;
  const char *name=(const char *)(uintptr_t)a[0];
  char drive='B';
  if (name[1]==':') {
    drive=name[0];
    if (drive>='a' && drive<='z') drive=(char)(drive-'a'+'A');
    if (drive!='B' && (drive!='C' || !s->hal->usb_volume)) return K_ENODEV;
    name+=2;
    if (*name=='\\') ++name;
  }
  size_t length=strlen(name);
  if (!length || length>K_RUN_MAX_NAME) return K_EINVAL;
  struct k_run_request candidate={.count=1,.used=(uint8_t)(length+1),.drive=drive};
  memcpy(candidate.text,name,length+1);
  if (arguments) {
    if (!span(s,a[1],a[2],false)) return K_EFAULT;
    const char *tail=(const char *)(uintptr_t)a[1];
    size_t i=0;
    while (i<a[2]) {
      while (i<a[2] && run_separator(tail[i])) ++i;
      if (i==a[2]) break;
      if (candidate.count==K_RUN_MAX_ARGS) return K_ERANGE;
      candidate.offsets[candidate.count++]=candidate.used;
      bool quoted=tail[i]=='"';
      if (quoted) ++i;
      while (i<a[2] && !(quoted ? tail[i]=='"' : run_separator(tail[i]))) {
        unsigned char byte=(unsigned char)tail[i++];
        if (byte<' ' || byte>'~' || byte=='"') return K_EINVAL;
        candidate.text[candidate.used++]=(char)byte;
      }
      if (quoted) {
        if (i==a[2]) return K_EINVAL;
        ++i;
        if (i<a[2] && !run_separator(tail[i])) return K_EINVAL;
      }
      candidate.text[candidate.used++]=0;
    }
  }
  s->pending_run=candidate;
  return K_OK;
}

static int64_t read_disk_call(const struct k_services *s,uint64_t number,const uint64_t arguments[4]) {
  return s->read_disk_v1 ? s->read_disk_v1(s,number,arguments) : K_ENODEV;
}

int64_t k_syscall(struct k_services *s, uint64_t number, const uint64_t a[4]) {
  if (!s || !s->hal || !s->heap || !s->vfs || !a || s->hal->version!=K_HAL_VERSION) return K_EINVAL;
  switch (number) {
    case K_SYS_ABI_VERSION:return 1;
    case K_SYS_TICKS:return (int64_t)s->hal->ticks();
    case K_SYS_LOG:
      if (a[1]>K_NATIVE_LOG_MAX || !span(s,a[0],a[1],false)) return K_EFAULT;
      s->hal->write((const char *)(uintptr_t)a[0],(size_t)a[1]);return (int64_t)a[1];
    case K_SYS_ALLOC: {
      if (s->span_count) return K_ENOSYS; /* process heap growth is a separate ABI extension */
      if (!a[0] || a[0]>SIZE_MAX) return K_EINVAL;
      void *p=k_alloc(s->heap,(size_t)a[0]);
      if (!p) return K_ENOMEM;
      if (!span(s,(uintptr_t)p,a[0],true)) { k_free(s->heap,p);return K_EFAULT; }
      return (int64_t)(uintptr_t)p;
    }
    case K_SYS_FREE:
      if (!span(s,a[0],1,true)) return K_EFAULT;
      return k_free(s->heap,(void *)(uintptr_t)a[0]);
    case K_SYS_FILE_PUT:
      if (!caller_name(s,a[0]) || !span(s,a[1],a[2],number==K_SYS_FILE_GET)) return K_EFAULT;
      return k_file_put(s->vfs,(const char *)(uintptr_t)a[0],(const void *)(uintptr_t)a[1],(size_t)a[2]);
    case K_SYS_FILE_GET: {
      if (!caller_name(s,a[0]) || !span(s,a[1],a[2],number==K_SYS_FILE_GET)) return K_EFAULT;
      size_t n=0;int error=k_file_get(s->vfs,(const char *)(uintptr_t)a[0],(void *)(uintptr_t)a[1],(size_t)a[2],&n);
      return error ? error : (int64_t)n;
    }
    case K_SYS_DISK_READ:case K_SYS_DISK_WRITE:
      if (!caller_name(s,a[0]) || !span(s,a[1],a[2],number==K_SYS_DISK_READ)) return K_EFAULT;
      if (a[2]>65536 || a[3]>UINT32_MAX) return K_ERANGE;
      if (!s->disk) return read_disk_call(s,number,a);
      if (number==K_SYS_DISK_WRITE) {
        int e=k_fat_write(s->disk,(const char *)(uintptr_t)a[0],(uint32_t)a[3],(const void *)(uintptr_t)a[1],(size_t)a[2]);
        return e ? e:(int64_t)a[2];
      } else {
        size_t used=0;int e=k_fat_read(s->disk,(const char *)(uintptr_t)a[0],(uint32_t)a[3],(void *)(uintptr_t)a[1],(size_t)a[2],&used);
        return e ? e:(int64_t)used;
      }
    case K_SYS_DISK_CREATE:case K_SYS_DISK_TRUNCATE:case K_SYS_DISK_UNLINK:case K_SYS_DISK_SIZE: {
      if (!caller_name(s,a[0])) return K_EFAULT;
      if (!s->disk) return read_disk_call(s,number,a);
      const char *name=(const char *)(uintptr_t)a[0];
      if (number==K_SYS_DISK_CREATE) return k_fat_create(s->disk,name);
      if (number==K_SYS_DISK_UNLINK) return k_fat_unlink(s->disk,name);
      if (number==K_SYS_DISK_TRUNCATE) return a[1]>UINT32_MAX ? K_ERANGE:k_fat_truncate(s->disk,name,(uint32_t)a[1]);
      uint32_t size=0;int e=k_fat_stat(s->disk,name,&size);return e ? e:(int64_t)size;
    }
    case K_SYS_SHELL_RUN:case K_SYS_SHELL_RUN_ARGS:
      return shell_run(s,a,number==K_SYS_SHELL_RUN_ARGS);
    case K_SYS_DISK_REPLACE: {
      size_t limit=s->disk && s->disk->journal_version>=3 ? k_fat_replace_limit(s->disk):K_FAT_REPLACE_MAX;
      if (!a[2] || a[2]>limit) return K_ERANGE;
      if (a[3]) return K_EINVAL;
      if (!caller_name(s,a[0]) || !span(s,a[1],a[2],false)) return K_EFAULT;
      return s->disk ? k_fat_replace(s->disk,(const char *)(uintptr_t)a[0],
                                     (const void *)(uintptr_t)a[1],(size_t)a[2]):read_disk_call(s,number,a);
    }
    case K_SYS_DISK_REPLACE_STREAM:return replace_stream_call(s,a);
    case K_SYS_DISK_FLUSH:return s->disk ? k_fat_flush(s->disk):read_disk_call(s,number,a);
    case K_SYS_CONSOLE_READ: {
      if (!s->interactive || !s->hal->read_char) return K_ENOSYS;
      int character=s->hal->read_char();
      if (character>=0) return character;
      if (s->hal->idle && s->hal->irq_save && s->hal->irq_restore) {
        uintptr_t flags=s->hal->irq_save();
        s->hal->idle();
        s->hal->irq_restore(flags);
      }
      return K_EBUSY;
    }
    case K_SYS_DISK_LIST:
      if (!span(s,a[1],13,true)) return K_EFAULT;
      if (a[0]>UINT32_MAX) return K_ERANGE;
      if (!s->disk) return read_disk_call(s,number,a);
      return k_fat_list(s->disk,(uint32_t)a[0],(char *)(uintptr_t)a[1]);
    default:return K_ENOSYS;
  }
}
