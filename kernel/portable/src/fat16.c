/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/fat_replace.h>
#include "crc32.h"
#include "fat_name.h"
#include <string.h>
static uint16_t r16(const unsigned char *p) {return (uint16_t)(p[0]|(uint16_t)p[1]<<8);}
static uint32_t r32(const unsigned char *p) {return r16(p)|(uint32_t)r16(p+2)<<16;}
static void w16(unsigned char *p,uint16_t n) {p[0]=(unsigned char)n;p[1]=(unsigned char)(n>>8);}
static void w32(unsigned char *p,uint32_t n) {w16(p,(uint16_t)n);w16(p+2,(uint16_t)(n>>16));}
#ifdef K_FAT_TEST_LINKS
extern void k_fat_test_link(void);
#endif
static uint16_t next(const struct k_fat *f,uint32_t c) {
#ifdef K_FAT_TEST_LINKS
  k_fat_test_link();
#endif
  return r16(f->fat+2*c);
}
static int failed(struct k_fat *f,int e) {if (e) f->mounted=false;return e;}
static int rd(struct k_fat *f,uint32_t s,void *p) {
  return failed(f,s>=f->total ? K_EIO:k_block_read_into(f->block,s,1,p,512));
}
static int wr(struct k_fat *f,uint32_t s,const void *p) {
  return failed(f,s>=f->total ? K_EIO:k_block_write(f->block,s,1,p));
}
static int sync_disk(struct k_fat *f) {return failed(f,k_block_flush(f->block));}
static int lock(struct k_fat *f) {
  if (f && f->busy) return K_EBUSY;
  if (!f || !f->mounted) return K_EIO;
  f->busy=true;return 0;
}
static int done(struct k_fat *f,int e) {f->busy=false;return e;}
static int lock_write(struct k_fat *f) {
  int error = lock(f);
  if (error) return error;
  if (f->readonly_dirs || f->block->read_only) return done(f, K_EROFS);
  return f->stream ? done(f, K_EBUSY) : K_OK;
}
static bool cluster(const struct k_fat *f,uint32_t c) {return c>=2 && c<f->clusters+2;}
static bool active(const unsigned char *e) {return e[0] && e[0]!=0xe5 && !(e[11]&8);}
static void directory_changed(struct k_fat *f) {
  if (f->directory_generation!=UINT64_MAX) ++f->directory_generation;
}
static struct k_fat_ref file_reference(const struct k_fat *f,unsigned index) {
  return (struct k_fat_ref){.slot=index,.generation=index<K_FAT_ROOT_MAX ? f->slot_generation[index] : 0,
                            .volume=f,.mount_generation=f->mount_generation};
}
static int find_name(struct k_fat *f,const char *name,unsigned *index) {
  unsigned char key[11];int e=fat_name83(name,key);if (e) return e;
  for (unsigned i=0;i<f->root_entries;++i) if (active(f->root+32*i) && !memcmp(f->root+32*i,key,11)) {*index=i;return 0;}
  return K_ENOENT;
}
static int find_kind(struct k_fat *f,const char *name,bool directory,unsigned *index) {
  int error=find_name(f,name,index);
  if (!error && !!(f->root[32u*(*index)+11]&0x10)!=directory) return K_ENOENT;
  return error;
}
static int find(struct k_fat *f,const char *name,unsigned *index) {
  return find_kind(f,name,false,index);
}
static unsigned vacant_root(const struct k_fat *f) {
  for (unsigned i=0;i<f->root_entries;++i)
    if (f->slot_generation[i]!=UINT32_MAX && (!f->root[i*32] || f->root[i*32]==0xe5)) return i;
  return f->root_entries;
}
static int root_save(struct k_fat *f,unsigned i) {return wr(f,f->root_sector+i/16,f->root+(i/16)*512);}
static int fat_save(struct k_fat *f) {
  for (unsigned copy=0;copy<f->copies;++copy)
    for (unsigned s=0;s<f->fat_sectors;++s) {
      int e=wr(f,f->fat_sector+copy*f->fat_sectors+s,f->fat+s*512);if (e) return e;
    }
  return sync_disk(f);
}
static uint32_t count_for(const struct k_fat *f,uint32_t bytes) {
  uint32_t size=(uint32_t)f->spc*512;return bytes/size+(bytes%size!=0);
}
static bool mark_once(unsigned char *bits,unsigned n) {
  unsigned char bit=(unsigned char)(1u<<(n%8));
  bool fresh=!(bits[n/8]&bit);
  bits[n/8]|=bit;
  return fresh;
}
static uint32_t cluster_sector(const struct k_fat *f,uint32_t c) {
  return f->data_sector+(c-2)*f->spc;
}
static int claim_file(struct k_fat *f,const unsigned char *entry) {
  uint32_t c=r16(entry+26),count=count_for(f,r32(entry+28));
  if (!count) return c ? K_EIO : K_OK;
  for (uint32_t i=0;i<count;++i) {
    if (!cluster(f,c) || !mark_once(f->seen,c)) return K_EIO;
    c=next(f,c);
  }
  return c>=0xfff8 ? K_OK : K_EIO;
}
static const struct k_fat_child *find_child(const struct k_fat *f,unsigned parent,const unsigned char key[11]) {
  for (unsigned i=0;i<f->child_count;++i) {
    const struct k_fat_child *child=&f->dir_cache->entries[i];
    if (child->parent==parent && !memcmp(child->entry,key,11)) return child;
  }
  return NULL;
}
static int file_slot(struct k_fat *f,const char *name,unsigned *slot) {
  if (!f->dir_cache || !name) return find(f,name,slot);
  char directory[13];
  size_t n=0;
  while (n<sizeof(directory) && name[n] && name[n]!='\\') ++n;
  if (n==sizeof(directory) || name[n]!='\\') return find(f,name,slot);
  memcpy(directory,name,n);
  directory[n]=0;
  unsigned parent;
  if (find_kind(f,directory,true,&parent)) return K_EINVAL;
  unsigned char key[11];
  int error=fat_name83(name+n+1,key);
  if (error) return error;
  const struct k_fat_child *child=find_child(f,parent,key);
  if (!child) return K_ENOENT;
  *slot=K_FAT_ROOT_MAX+(unsigned)(child-f->dir_cache->entries);
  return K_OK;
}
static const unsigned char *file_entry(const struct k_fat *f,unsigned slot) {
  return slot<K_FAT_ROOT_MAX ? f->root+32u*slot : f->dir_cache->entries[slot-K_FAT_ROOT_MAX].entry;
}
static int index_directory(struct k_fat *f,unsigned parent,unsigned *remaining) {
  const unsigned char *directory=f->root+32*parent;
  uint32_t first=r16(directory+26),c=first;
  if (r32(directory+28)) return K_EIO;
  bool ended=false;
  do {
    if (!cluster(f,c) || !mark_once(f->seen,c) || *remaining<f->spc) return K_EIO;
    *remaining-=f->spc;
    for (unsigned s=0;s<f->spc;++s) {
      int error=rd(f,cluster_sector(f,c)+s,f->scratch);
      if (error) return error;
      for (unsigned i=0;i<16;++i) {
        const unsigned char *entry=f->scratch+32*i;
        if (c==first && !s && i<2) {
          const char *dot=i ? "..         " : ".          ";
          if (memcmp(entry,dot,11) || entry[11]!=0x10 || r16(entry+20) ||
              r16(entry+26)!=(i ? 0:first) || r32(entry+28)) return K_EIO;
          continue;
        }
        if (!entry[0]) {ended=true;continue;}
        if (entry[0]==0xe5) continue;
        if (ended) return K_EIO;
        if (entry[11]&0xd8 || r16(entry+20) || entry[0]=='.') return K_ENOSYS;
        if (find_child(f,parent,entry)) return K_EIO;
        error=claim_file(f,entry);
        if (error) return error;
        /* At most 16 entries per sector charged against remaining. */
        struct k_fat_child *child=&f->dir_cache->entries[f->child_count++];
        child->parent=(uint16_t)parent;
        memcpy(child->entry,entry,32);
      }
    }
    c=next(f,c);
  } while (c<0xfff8);
  return K_OK;
}
static bool directory_has_children(const struct k_fat *f,unsigned parent) {
  for (unsigned i=0;i<f->child_count;++i)
    if (f->dir_cache->entries[i].parent==parent) return true;
  return false;
}
static int validate(struct k_fat *f) {
  memset(f->seen,0,sizeof(f->seen));
  f->child_count=0;
  unsigned directory_sectors=K_FAT_SUBDIR_SECTORS;
  bool ended=false;
  for (unsigned i=0;i<f->root_entries;++i) {
    unsigned char *e=f->root+i*32;
    if (!e[0]) {ended=true;continue;}
    if (e[0]==0xe5) continue;
    if (ended) return K_EIO;
    if (e[11]==0x0f) return K_ENOSYS;
    if ((e[11]&0x18)==8) continue; /* volume label */
    if (e[11]&0xc8 || r16(e+20) || ((e[11]&0x10) && !f->dir_cache)) return K_ENOSYS;
    for (unsigned j=0;j<i;++j) if (active(f->root+j*32) && !memcmp(e,f->root+j*32,11)) return K_EIO;
    int error=(e[11]&0x10) ? index_directory(f,i,&directory_sectors) : claim_file(f,e);
    if (error) return error;
  }
  for (uint32_t c=2;c<f->clusters+2;++c) {
    uint16_t n=next(f,c);
    if (n && n!=0xfff7 && !(f->seen[c/8]&(1u<<(c%8)))) return K_EIO;
  }
  f->directory_sectors=(uint16_t)(K_FAT_SUBDIR_SECTORS-directory_sectors);
  return 0;
}
/* The prepared volume's boot marker selects the journal format. Since v4,
 * LBA 2 is the atomic commit record for the separately persisted body. */
enum {
  JOURNAL_LBA=2, JOURNAL_REDO=1, JOURNAL_EMPTY=2, JOURNAL_DELETE=3,
  JOURNAL_RENAME=4, JOURNAL_ATTRIBUTES=5, JOURNAL_TIMES=6, JOURNAL_MKDIR=7,
  JOURNAL_RMDIR=8, JOURNAL_SERIAL=9,
  JOURNAL_CRC=508, LEGACY_MAX_CHAIN=8, PACKED_MAX_CHAIN=128, LINKS_PER_SECTOR=256
};
enum { JOURNAL_FIELDS_SIZE=76, PACKED_FAT_CRC=JOURNAL_FIELDS_SIZE+4*PACKED_MAX_CHAIN,
       PACKED_USED=PACKED_FAT_CRC+8*PACKED_MAX_CHAIN, PACKED_SIZE=K_FAT_REDO_PACKED_SECTORS*512,
       WIDE_LINK_SECTORS=K_FAT_REDO_MAX_LINKS/LINKS_PER_SECTOR,
       WIDE_CRC_LBA=K_FAT_REDO_BODY_LBA+1+2*WIDE_LINK_SECTORS,
       WIDE_END_LBA=K_FAT_REDO_BODY_LBA+K_FAT_REDO_WIDE_SECTORS };
enum { FRESH, OLD };
_Static_assert(LEGACY_MAX_CHAIN*512u==K_FAT_REPLACE_MAX,"redo sector layout");
_Static_assert(LEGACY_MAX_CHAIN*K_FAT_MAX_CLUSTER_SECTORS*512u==K_FAT_REPLACE_V3_MAX,"redo stream limit");
_Static_assert(PACKED_USED==1612 && PACKED_USED<=PACKED_SIZE,"redo v4/v5 body layout");
_Static_assert(K_FAT_REDO_MAX_LINKS==4096 && WIDE_CRC_LBA*512+K_FAT_MAX_SECTORS*4==WIDE_END_LBA*512,
               "redo v6 body layout");

static void replace_entry(unsigned char *entry,const unsigned char *key,uint16_t fresh,uint32_t size) {
  if (!entry[0] || entry[0]==0xe5) memset(entry,0,32);
  memcpy(entry,key,11);
  entry[11]|=0x20;
  w16(entry+26,fresh);
  w32(entry+28,size);
}
static void deleted_entry(unsigned char *entry) {
  entry[0]=0xe5;
  w16(entry+26,0);
  w32(entry+28,0);
}
static void directory_entry(unsigned char *entry,const void *key,uint16_t first) {
  memset(entry,0,32);
  memcpy(entry,key,11);
  entry[11]=0x10;
  w16(entry+26,first);
}

static bool journal_key(const unsigned char *key) {
  char name[13];unsigned char canonical[11];
  fat_format_name83(key,name);
  return !fat_name83(name,canonical) && !memcmp(canonical,key,11);
}
static unsigned journal_chain_limit(const struct k_fat *f) {
  if (f->journal_version>=6) return K_FAT_REDO_MAX_LINKS;
  return f->journal_version>=4 ? PACKED_MAX_CHAIN:LEGACY_MAX_CHAIN;
}
size_t k_fat_replace_limit(const struct k_fat *f) {
  if (f->journal_version>=7) {
    size_t bytes=K_FAT_REDO_MAX_LINKS*f->spc*512u;
    if (f->journal_version==K_FAT_JOURNAL_GEOMETRY) return bytes;
    static const size_t limits[]={K_FAT_REPLACE_V7_MAX,K_FAT_REPLACE_V8_MAX,K_FAT_REPLACE_V9_MAX};
    size_t limit=limits[f->journal_version-7];
    return bytes<limit ? bytes:limit;
  }
  if (f->journal_version==6) return K_FAT_REPLACE_V6_MAX;
  if (f->journal_version>=4) {
    size_t bytes=PACKED_MAX_CHAIN*f->spc*512u;
    size_t limit=f->journal_version==5 ? K_FAT_REPLACE_V5_MAX:K_FAT_REPLACE_V4_MAX;
    return bytes>limit ? limit:bytes;
  }
  if (f->journal_version==3) return LEGACY_MAX_CHAIN*f->spc*512u;
  return f->journal_version==2 ? K_FAT_REPLACE_MAX:512;
}

static uint16_t link_at(const struct replace_record *r,unsigned chain,unsigned i) {
  if (i+1<r->count[chain]) return r->clusters[chain][i+1];
  return chain==OLD ? r->old_end:0xffff;
}


static bool journal_times_valid(const unsigned char *before,const unsigned char *after) {
  if (memcmp(before,after,13) || memcmp(before+20,after+20,2) ||
      memcmp(before+26,after+26,6) || !memcmp(before+13,after+13,13)) return false;
  if (memcmp(before+13,after+13,5) && !bsd_fat_time_decode(r16(after+16),r16(after+14),after[13]).valid)
    return false;
  if (memcmp(before+18,after+18,2) && !bsd_fat_time_decode(r16(after+18),0,0).valid) return false;
  return !memcmp(before+22,after+22,4) || bsd_fat_time_decode(r16(after+24),r16(after+22),0).valid;
}

static bool journal_metadata_valid(const struct replace_record *r) {
  if (!active(r->before) || (r->before[11]&~0x27u) || r->old_end ||
      !journal_key(r->before) || !journal_key(r->after)) return false;
  if (r->state==JOURNAL_RENAME) {
    if ((r->before[11]&1) || !memcmp(r->before,r->after,11) ||
        memcmp(r->before+11,r->after+11,21)) return false;
  } else if (r->state==JOURNAL_ATTRIBUTES) {
    if (memcmp(r->before,r->after,11) || memcmp(r->before+12,r->after+12,20) ||
        (r->after[11]&~0x27u) || r->before[11]==r->after[11]) return false;
  } else if (!journal_times_valid(r->before,r->after)) return false;
  for (unsigned i=0;i<LEGACY_MAX_CHAIN;++i)
    if (r->clusters[FRESH][i] || r->clusters[OLD][i] || r->data_crc[i]) return false;
  for (unsigned sector=0;sector<K_FAT_MAX_SECTORS;++sector)
    if (r->fat_crc[sector]) return false;
  return true;
}

static bool journal_record_valid(struct k_fat *f,struct replace_record *r) {
  if (r->index>=f->root_entries) return false;
  bool mkdir=r->state==JOURNAL_MKDIR;
  bool rmdir=r->state==JOURNAL_RMDIR;
  if (r->state>=JOURNAL_RENAME && !mkdir && !rmdir) return journal_metadata_valid(r);
  unsigned size=r32(r->after+28),prior=0;
  bool has_prior=r->before[0] && r->before[0]!=0xe5;
  bool deleting=r->state==JOURNAL_DELETE || rmdir;
  if (!journal_key(deleting ? r->before:r->after)) return false;
  if (mkdir) {
    if (f->journal_version!=2 || !f->dir_cache || f->readonly_dirs || has_prior || size) return false;
    size=f->spc*512u;
  } else if (rmdir) {
    if (f->journal_version!=2 || !f->dir_cache || f->readonly_dirs || !has_prior || size ||
        !(r->before[11]&0x10) || (r->before[11]&0xc9) || r16(r->before+20) ||
        r32(r->before+28) || r16(r->before+26)!=r->clusters[OLD][0]) return false;
    unsigned clusters=0;
    while (clusters<LEGACY_MAX_CHAIN && r->clusters[OLD][clusters]) ++clusters;
    if (!clusters) return false;
    prior=clusters*f->spc*512u;
  } else if ((!size && f->journal_version!=2) || size>k_fat_replace_limit(f) ||
             (deleting && (!has_prior || size))) return false;
  if (has_prior && !rmdir) {
    prior=r32(r->before+28);
    if ((!deleting && memcmp(r->before,r->after,11)) || (r->before[11]&0xd9) ||
        r16(r->before+20) || prior>k_fat_replace_limit(f) ||
        r16(r->before+26)!=r->clusters[OLD][0]) return false;
  }
  r->count[FRESH]=count_for(f,size);
  r->count[OLD]=count_for(f,prior);
  unsigned limit=journal_chain_limit(f);
  if (r->count[FRESH]>limit || r->count[OLD]>limit) return false;
  if (r->count[OLD] ? r->old_end<0xfff8 : r->old_end!=0) return false;
  unsigned char touched[K_FAT_MAX_SECTORS/8]={0};
  memset(f->seen,0,sizeof(f->seen));
  for (unsigned side=0;side<2;++side) {
    for (unsigned i=0;i<r->count[side];++i) {
      uint16_t c=r->clusters[side][i];
      if (!cluster(f,c) || !mark_once(f->seen,c)) return false;
      mark_once(touched,c/LINKS_PER_SECTOR);
    }
    for (unsigned i=r->count[side];i<limit;++i)
      if (r->clusters[side][i]) return false;
  }
  for (unsigned s=0;s<K_FAT_MAX_SECTORS;++s)
    if (r->fat_crc[s] && !(touched[s/8]&(1u<<(s%8)))) return false;
  if (f->journal_version<3 && !mkdir)
    for (unsigned i=(size+511u)/512u;i<LEGACY_MAX_CHAIN;++i)
      if (r->data_crc[i]) return false;
  unsigned char expected[32];
  memcpy(expected,r->before,32);
  if (mkdir) directory_entry(expected,r->after,r->clusters[FRESH][0]);
  else if (deleting) deleted_entry(expected);
  else {
    replace_entry(expected,r->after,r->clusters[FRESH][0],size);
    if (!size && !has_prior) expected[11]|=r->after[11]&0x07;
  }
  return !memcmp(expected,r->after,32);
}


static void journal_read_fields(struct replace_record *r,const unsigned char *body) {
  r->index=r16(body);
  r->old_end=r16(body+2);
  r->root_crc=r32(body+4);
  memcpy(r->before,body+8,32);
  memcpy(r->after,body+40,32);
  r->stream_crc=r32(body+72);
}

static void journal_write_fields(const struct replace_record *r,unsigned char *body) {
  w16(body,r->index);
  w16(body+2,r->old_end);
  w32(body+4,r->root_crc);
  memcpy(body+8,r->before,32);
  memcpy(body+40,r->after,32);
  w32(body+72,r->stream_crc);
}

/* Older records repeat the before-image CRC for every link. Check that
 * repetitions agree and reconstruct the single CRC for each FAT sector. */
static bool journal_link_crc(const struct k_fat *f,struct replace_record *r,
                             unsigned char *seen,uint16_t c,uint32_t crc) {
  if (!c) return !crc;
  if (!cluster(f,c)) return false;
  unsigned sector=c/LINKS_PER_SECTOR;
  if (mark_once(seen,sector)) r->fat_crc[sector]=crc;
  return r->fat_crc[sector]==crc;
}

static bool journal_read_links(const struct k_fat *f,struct replace_record *r,
                               unsigned count,const unsigned char *links,const unsigned char *crcs) {
  unsigned char seen[K_FAT_MAX_SECTORS/8]={0};
  for (unsigned side=0;side<2;++side) for (unsigned i=0;i<count;++i) {
    unsigned at=side*count+i;
    uint16_t c=r16(links+2*at);
    r->clusters[side][i]=c;
    if (!journal_link_crc(f,r,seen,c,r32(crcs+4*at))) return false;
  }
  return true;
}

static int journal_packed_load(struct k_fat *f,struct replace_record *r,uint32_t crc) {
  unsigned char body[PACKED_SIZE];
  for (unsigned i=0;i<K_FAT_REDO_PACKED_SECTORS;++i) {
    int error=rd(f,K_FAT_REDO_BODY_LBA+i,body+i*512u);
    if (error) return error;
  }
  if (k_crc32(body,sizeof(body))!=crc) return K_EJOURNAL;
  for (unsigned i=PACKED_USED;i<sizeof(body);++i)
    if (body[i]) return K_EJOURNAL;
  journal_read_fields(r,body);
  return journal_read_links(f,r,PACKED_MAX_CHAIN,body+JOURNAL_FIELDS_SIZE,body+PACKED_FAT_CRC) &&
         journal_record_valid(f,r) ? K_OK:K_EJOURNAL;
}

static int journal_packed_store(struct k_fat *f,const struct replace_record *r,uint32_t *crc) {
  unsigned char body[PACKED_SIZE]={0};
  journal_write_fields(r,body);
  for (unsigned side=0;side<2;++side) for (unsigned i=0;i<r->count[side];++i) {
    unsigned at=side*PACKED_MAX_CHAIN+i;
    uint16_t c=r->clusters[side][i];
    w16(body+JOURNAL_FIELDS_SIZE+2*at,c);
    w32(body+PACKED_FAT_CRC+4*at,r->fat_crc[c/LINKS_PER_SECTOR]);
  }
  *crc=k_crc32(body,sizeof(body));
  for (unsigned i=0;i<K_FAT_REDO_PACKED_SECTORS;++i) {
    int error=wr(f,K_FAT_REDO_BODY_LBA+i,body+i*512u);
    if (error) return error;
  }
  return sync_disk(f);
}

/* The v6/v7 body is sector-aligned: fixed fields, two ordered link arrays,
 * and a CRC indexed by FAT sector. Read it once into the mount workspace. */
static int journal_wide_load(struct k_fat *f,struct replace_record *r,uint32_t expected) {
  uint32_t crc=UINT32_MAX;
  unsigned char *p=f->scratch;
  for (unsigned lba=K_FAT_REDO_BODY_LBA;lba<WIDE_END_LBA;++lba) {
    int error=rd(f,lba,p);
    if (error) return error;
    crc=k_crc32_update(crc,p,512);
    if (lba==K_FAT_REDO_BODY_LBA) {
      journal_read_fields(r,p);
      for (unsigned i=JOURNAL_FIELDS_SIZE;i<512;++i)
        if (p[i]) return K_EJOURNAL;
    } else if (lba<WIDE_CRC_LBA) {
      unsigned part=lba-K_FAT_REDO_BODY_LBA-1;
      uint16_t *links=r->clusters[part/WIDE_LINK_SECTORS]+(part%WIDE_LINK_SECTORS)*LINKS_PER_SECTOR;
      for (unsigned i=0;i<LINKS_PER_SECTOR;++i) links[i]=r16(p+2*i);
    } else {
      uint32_t *crcs=r->fat_crc+(lba-WIDE_CRC_LBA)*128u;
      for (unsigned i=0;i<128;++i) crcs[i]=r32(p+4*i);
    }
  }
  return ~crc==expected && journal_record_valid(f,r) ? K_OK:K_EJOURNAL;
}

static int journal_wide_store(struct k_fat *f,const struct replace_record *r,uint32_t *checksum) {
  uint32_t crc=UINT32_MAX;
  unsigned char *p=f->scratch;
  for (unsigned lba=K_FAT_REDO_BODY_LBA;lba<WIDE_END_LBA;++lba) {
    if (lba==K_FAT_REDO_BODY_LBA) {
      memset(p,0,512);
      journal_write_fields(r,p);
    } else if (lba<WIDE_CRC_LBA) {
      unsigned part=lba-K_FAT_REDO_BODY_LBA-1;
      const uint16_t *links=r->clusters[part/WIDE_LINK_SECTORS]+(part%WIDE_LINK_SECTORS)*LINKS_PER_SECTOR;
      for (unsigned i=0;i<LINKS_PER_SECTOR;++i) w16(p+2*i,links[i]);
    } else {
      const uint32_t *crcs=r->fat_crc+(lba-WIDE_CRC_LBA)*128u;
      for (unsigned i=0;i<128;++i) w32(p+4*i,crcs[i]);
    }
    crc=k_crc32_update(crc,p,512);
    int error=wr(f,lba,p);
    if (error) return error;
  }
  *checksum=~crc;
  return sync_disk(f);
}

/* A serial transition is the one record whose old boot CRC need not match
 * the currently observed sector. Both complete candidate images must match
 * before replay is permitted. On success boot contains the new image. */
static int journal_serial_load(struct k_fat *f,unsigned char *boot) {
  const unsigned char *p=f->scratch;
  uint32_t old_crc=r32(p+12),new_crc=r32(p+16);
  uint32_t old_serial=r32(p+20),new_serial=r32(p+24);
  if (f->journal_version!=2 || boot[38]!=0x29 || old_serial==new_serial || old_crc==new_crc)
    return K_EJOURNAL;
  for (unsigned i=28;i<JOURNAL_CRC;++i) if (p[i]) return K_EJOURNAL;
  for (unsigned i=0;i<4;++i)
    if (boot[39+i]!=p[20+i] && boot[39+i]!=p[24+i]) return K_EJOURNAL;
  w32(boot+39,old_serial);
  if (k_crc32(boot,512)!=old_crc) return K_EJOURNAL;
  w32(boot+39,new_serial);
  return k_crc32(boot,512)==new_crc ? K_OK:K_EJOURNAL;
}

static int journal_load(struct k_fat *f,struct replace_record *r,bool *pending,
                        unsigned char *boot,bool *serial_pending) {
  int error=rd(f,JOURNAL_LBA,f->scratch);
  if (error) return error;
  const unsigned char *p=f->scratch;
  uint16_t state=r16(p+10);
  if (memcmp(p,"BSDFAJ",6) || k_fat_journal_version(p[6])!=f->journal_version || p[7] ||
      r16(p+8)!=f->journal_version ||
      r32(p+JOURNAL_CRC)!=k_crc32(p,JOURNAL_CRC)) return K_EJOURNAL;
  *serial_pending=false;
  if (state==JOURNAL_SERIAL) {
    error=journal_serial_load(f,boot);
    if (!error) {*serial_pending=true;*pending=false;}
    return error;
  }
  if (state>JOURNAL_RMDIR || (state>JOURNAL_REDO && f->journal_version!=2) ||
      r32(p+12)!=f->boot_crc) return K_EJOURNAL;
  static const uint8_t legacy_record_used[]={0,104,216,188};
  unsigned used=!state ? 16:f->journal_version>=4 ? 20:legacy_record_used[f->journal_version];
  if (state==JOURNAL_MKDIR) used=188;
  if (state==JOURNAL_RMDIR) used=184;
  for (unsigned i=used;i<JOURNAL_CRC;++i) if (p[i]) return K_EJOURNAL;
  *pending=state!=0;
  if (!*pending) return K_OK;
  memset(r,0,sizeof(*r));
  r->state=state;
  if (f->journal_version>=6) return journal_wide_load(f,r,r32(p+16));
  if (f->journal_version>=4) return journal_packed_load(f,r,r32(p+16));
  r->index=r16(p+16);
  if (f->journal_version==1) {
    r->clusters[FRESH][0]=r16(p+18);r->clusters[OLD][0]=r16(p+20);r->old_end=r16(p+22);
    r->root_crc=r32(p+24);
    unsigned char seen[K_FAT_MAX_SECTORS/8]={0};
    for (unsigned side=0;side<2;++side)
      if (!journal_link_crc(f,r,seen,r->clusters[side][0],r32(p+28+4*side))) return K_EJOURNAL;
    r->data_crc[0]=r32(p+36);
    memcpy(r->before,p+40,32);
    memcpy(r->after,p+72,32);
  } else {
    r->old_end=r16(p+18);r->root_crc=r32(p+20);
    memcpy(r->before,p+24,32);
    memcpy(r->after,p+56,32);
    if (!journal_read_links(f,r,LEGACY_MAX_CHAIN,p+88,p+120)) return K_EJOURNAL;
    if (f->journal_version==3 || state==JOURNAL_MKDIR) r->stream_crc=r32(p+184);
    else for (unsigned i=0;i<LEGACY_MAX_CHAIN;++i) r->data_crc[i]=r32(p+184+4*i);
  }
  if (state<JOURNAL_RENAME && ((state!=JOURNAL_REDO)!=(r32(r->after+28)==0))) return K_EJOURNAL;
  return journal_record_valid(f,r) ? K_OK:K_EJOURNAL;
}

static int journal_store_crc(struct k_fat *f,const struct replace_record *r,uint32_t body_crc,
                             bool verify,uint32_t boot_crc) {
  unsigned char *p=f->scratch;
  memset(p,0,512);
  memcpy(p,"BSDFAJ",6);
  p[6]=f->journal_version==K_FAT_JOURNAL_GEOMETRY ? 'A':'0'+f->journal_version;
  w16(p+8,f->journal_version);
  w32(p+12,boot_crc);
  if (r) {
    w16(p+10,r->state);
    if (f->journal_version>=4) {
      w32(p+16,body_crc);
    } else if (f->journal_version==1) {
      w16(p+16,r->index);
      w16(p+18,r->clusters[FRESH][0]);w16(p+20,r->clusters[OLD][0]);w16(p+22,r->old_end);
      w32(p+24,r->root_crc);
      w32(p+28,r->fat_crc[r->clusters[FRESH][0]/LINKS_PER_SECTOR]);
      if (r->count[OLD]) w32(p+32,r->fat_crc[r->clusters[OLD][0]/LINKS_PER_SECTOR]);
      w32(p+36,r->data_crc[0]);
      memcpy(p+40,r->before,32);
      memcpy(p+72,r->after,32);
    } else {
      w16(p+16,r->index);
      w16(p+18,r->old_end);w32(p+20,r->root_crc);
      memcpy(p+24,r->before,32);
      memcpy(p+56,r->after,32);
      for (unsigned side=0;side<2;++side) for (unsigned i=0;i<r->count[side];++i) {
        unsigned at=side*LEGACY_MAX_CHAIN+i;
        uint16_t c=r->clusters[side][i];
        w16(p+88+2*at,c);
        w32(p+120+4*at,r->fat_crc[c/LINKS_PER_SECTOR]);
      }
      if (f->journal_version==3 || r->state==JOURNAL_MKDIR) w32(p+184,r->stream_crc);
      else for (unsigned i=0;i<LEGACY_MAX_CHAIN;++i) w32(p+184+4*i,r->data_crc[i]);
    }
  }
  const uint32_t checksum=k_crc32(p,JOURNAL_CRC);
  w32(p+JOURNAL_CRC,checksum);
  int error=wr(f,JOURNAL_LBA,p);
  if (!error) error=sync_disk(f);
  if (!error && verify) {
    error=rd(f,JOURNAL_LBA,p);
    if (!error && (r32(p+JOURNAL_CRC)!=checksum || k_crc32(p,JOURNAL_CRC)!=checksum))
      error=K_EIO;
  }
  return error;
}
static int journal_store(struct k_fat *f,const struct replace_record *r,uint32_t body_crc,bool verify) {
  return journal_store_crc(f,r,body_crc,verify,f->boot_crc);
}

/* All changed entries in one atomic FAT sector must describe the same
 * side of publication. Restore its before-image for the full mirror and
 * ownership checks, accepting different states in separate sectors. */
static bool journal_normalize_fat(const struct replace_record *r,unsigned sector,unsigned char *bytes) {
  bool before=true,after=true,touched=false;
  for (unsigned side=0;side<2;++side) for (unsigned i=0;i<r->count[side];++i) {
    unsigned c=r->clusters[side][i];
    if (c/LINKS_PER_SECTOR!=sector) continue;
    unsigned char *p=bytes+(c%LINKS_PER_SECTOR)*2;
    uint16_t old=side==OLD ? link_at(r,side,i):0;
    uint16_t final=side==FRESH ? link_at(r,side,i):0;
    before=before && r16(p)==old;
    after=after && r16(p)==final;
    w16(p,old);
    touched=true;
  }
  return !touched || ((before || after) && k_crc32(bytes,512)==r->fat_crc[sector]);
}
static bool journal_normalize_root(struct k_fat *f,const struct replace_record *r) {
  unsigned char *entry=f->root+r->index*32u;
  if (memcmp(entry,r->before,32) && memcmp(entry,r->after,32)) return false;
  memcpy(entry,r->before,32);
  return k_crc32(f->root+(r->index/16u)*512u,512)==r->root_crc;
}
static void journal_apply(struct k_fat *f,const struct replace_record *r) {
  for (unsigned side=0;side<2;++side) for (unsigned i=0;i<r->count[side];++i)
    w16(f->fat+2u*r->clusters[side][i],side==OLD ? 0:link_at(r,side,i));
  memcpy(f->root+r->index*32u,r->after,32);
}
static int journal_write_fat(struct k_fat *f,unsigned sector) {
  for (unsigned copy=0;copy<f->copies;++copy) {
    int error=wr(f,f->fat_sector+copy*f->fat_sectors+sector,f->fat+sector*512u);
    if (error) return error;
  }
  return K_OK;
}
static int journal_verify_sector(struct k_fat *f,uint32_t lba,const unsigned char *expected) {
  int error=rd(f,lba,f->scratch);
  if (!error && memcmp(f->scratch,expected,512)) error=K_EIO;
  return error;
}

/* The state-9 anchor is already durable (or its write was unacknowledged).
 * Do not publish the new in-memory fingerprint until both sectors are safe. */
static int journal_serial_finish(struct k_fat *f,const unsigned char *boot) {
  uint32_t crc=k_crc32(boot,512);
  int error=wr(f,0,boot);
  if (!error) error=sync_disk(f);
  if (!error) error=journal_verify_sector(f,0,boot);
  if (!error) error=journal_store_crc(f,0,0,true,crc);
  if (error) return failed(f,K_EUNCERTAIN);
  f->boot_crc=crc;
  memcpy(f->boot_id,boot+39,K_FAT_BOOT_ID_BYTES);
  f->boot_id_valid=true;
  return K_OK;
}

static int journal_verify_metadata(struct k_fat *f,const unsigned char *written,unsigned index) {
  for (unsigned sector=0;sector<f->fat_sectors;++sector) {
    if (!(written[sector/8]&(1u<<(sector%8)))) continue;
    for (unsigned copy=0;copy<f->copies;++copy) {
      int error=journal_verify_sector(f,f->fat_sector+copy*f->fat_sectors+sector,f->fat+sector*512u);
      if (error) return error;
    }
  }
  unsigned root_sector=index/16u;
  return journal_verify_sector(f,f->root_sector+root_sector,f->root+root_sector*512u);
}

static int journal_publish(struct k_fat *f,const struct replace_record *r,bool verify) {
  unsigned char written[K_FAT_MAX_SECTORS/8]={0};
  int error=K_OK;
  for (unsigned side=0;side<2;++side) for (unsigned i=0;i<r->count[side];++i) {
    unsigned sector=r->clusters[side][i]/LINKS_PER_SECTOR;
    if (!mark_once(written,sector)) continue;
    error=journal_write_fat(f,sector);
    if (error) return failed(f,K_EUNCERTAIN);
  }
  if (!error) error=root_save(f,r->index);
  if (!error) error=sync_disk(f);
  if (!error && verify) error=journal_verify_metadata(f,written,r->index);
  /* Leave the durable redo record eligible for another replay until every
   * mapped metadata sector is stable, including on a second interruption. */
  if (!error) error=journal_store(f,0,0,verify);
  return error ? failed(f,K_EUNCERTAIN):K_OK;
}
/* Only logical data sectors, including zero padding of the last sector,
 * participate in a redo. Cluster slack is outside the file. */
static uint32_t staged_lba(struct k_fat *f,const struct replace_record *r,unsigned sector) {
  uint16_t c=r->clusters[FRESH][sector/f->spc];
  return f->data_sector+(uint32_t)(c-2)*f->spc+sector%f->spc;
}
static int journal_verify_staged(struct k_fat *f,const struct replace_record *record) {
  const bool mkdir=record->state==JOURNAL_MKDIR;
  const bool stream=f->journal_version>=3 || mkdir;
  const unsigned size=mkdir ? f->spc*512u : r32(record->after+28);
  const unsigned sectors=(record->state==JOURNAL_REDO || mkdir) ? (size+511u)/512u:0;
  uint32_t crc=UINT32_MAX;
  for (unsigned i=0;i<sectors;++i) {
    int error=rd(f,staged_lba(f,record,i),f->scratch);
    if (error) return error;
    if (stream) {
      crc=k_crc32_update(crc,f->scratch,512);
    } else if (k_crc32(f->scratch,512)!=record->data_crc[i]) {
      return K_EJOURNAL;
    }
  }
  if (stream) {
    if (~crc!=record->stream_crc) return K_EJOURNAL;
    if (size%512u)
      for (unsigned i=size%512u;i<512;++i)
        if (f->scratch[i]) return K_EJOURNAL;
  }
  return K_OK;
}

enum mount_mode { MOUNT_NORMAL, MOUNT_JOURNAL2, MOUNT_READONLY_DIRS };
static int load_volume(struct k_fat *f,enum mount_mode mode) {
  struct k_block *b=f->block;
  int e=k_block_read_into(b,0,1,f->scratch,sizeof(f->scratch));if (e) return e;
  unsigned char *p=f->scratch;
  uint32_t total16=r16(p+19),total32=r32(p+32);
  f->total=total16 ? total16:total32;f->spc=p[13];f->copies=p[16];
  f->fat_sector=r16(p+14);f->fat_sectors=r16(p+22);f->root_entries=r16(p+17);
  if (r16(p+510)!=0xaa55 || r16(p+11)!=512 || !f->spc ||
      f->spc>K_FAT_MAX_CLUSTER_SECTORS || (f->spc&(f->spc-1)) ||
      !f->fat_sector || !f->fat_sectors || f->fat_sectors>K_FAT_MAX_SECTORS || !f->copies || f->copies>2 ||
      !f->root_entries || f->root_entries>K_FAT_ROOT_MAX || f->root_entries%16 || r32(p+28) ||
      (total16 && total32) || f->total>b->sectors) return K_EINVAL;
  f->root_sector=f->fat_sector+(uint32_t)f->copies*f->fat_sectors;
  f->data_sector=f->root_sector+f->root_entries/16;
  if (f->total<=f->data_sector) return K_EINVAL;
  f->clusters=(f->total-f->data_sector)/f->spc;
  if (f->clusters<4085 || f->clusters>65518 ||
      f->clusters+2>(uint32_t)f->fat_sectors*LINKS_PER_SECTOR) return K_EINVAL;
  unsigned char media=p[21];
  if (p[38]==0x29) {
    memcpy(f->boot_id,p+39,K_FAT_BOOT_ID_BYTES);
    f->boot_id_valid=true;
    if (memcmp(p+43,"NO NAME    ",K_FAT_LABEL_BYTES))
      memcpy(f->boot_label,p+43,K_FAT_LABEL_BYTES);
  }
  struct replace_record *record=&f->redo;
  bool pending=false,serial_pending=false;
  unsigned char boot[512];
  if (mode==MOUNT_JOURNAL2 && (b->read_only || memcmp(p+3,"BSDJRNL2",8))) return K_EROFS;
  if (!memcmp(p+3,"BSDJRNL",7)) {
    unsigned version=k_fat_journal_version(p[10]);
    unsigned min_reserved=version>=6 ? WIDE_END_LBA:
        version>=4 ? K_FAT_REDO_BODY_LBA+K_FAT_REDO_PACKED_SECTORS:JOURNAL_LBA+1u;
    if (!version || f->fat_sector<min_reserved || f->copies!=2) return K_EJOURNAL;
    f->journal_version=(uint8_t)version;
    f->boot_crc=k_crc32(p,512);
    memcpy(boot,p,sizeof(boot));
    e=journal_load(f,record,&pending,boot,&serial_pending);
    if (e) return e;
    if (f->readonly_dirs && (pending || serial_pending)) return K_EJOURNAL;
  }
  for (unsigned s=0;s<f->fat_sectors;++s) {
    unsigned char *primary=f->fat+s*512u;
    e=rd(f,f->fat_sector+s,primary);if (e) return e;
    if (pending && !journal_normalize_fat(record,s,primary)) return K_EJOURNAL;
    if (f->copies==2) {
      e=rd(f,f->fat_sector+f->fat_sectors+s,f->scratch);if (e) return e;
      if (pending && !journal_normalize_fat(record,s,f->scratch)) return K_EJOURNAL;
      if (memcmp(f->scratch,primary,512)) return pending ? K_EJOURNAL:K_EIO;
    }
  }
  if (r16(f->fat)!=(uint16_t)(0xff00|media) || r16(f->fat+2)!=0xffff)
    return pending ? K_EJOURNAL:K_EIO;
  for (unsigned s=0;s<f->root_entries/16;++s) {e=rd(f,f->root_sector+s,f->root+s*512);if (e) return e;}
  if (pending && !journal_normalize_root(f,record)) return K_EJOURNAL;
  e=validate(f);if (e) return pending ? K_EJOURNAL:e;
  if (pending) {
    if (record->state==JOURNAL_RMDIR && directory_has_children(f,record->index)) return K_EJOURNAL;
    e=journal_verify_staged(f,record);if (e) return e;
    journal_apply(f,record);
    if (validate(f) || (record->state==JOURNAL_MKDIR && directory_has_children(f,record->index)))
      return K_EJOURNAL;
    if (b->read_only) return K_EROFS;
    e=journal_publish(f,record,false);if (e) return e;
    f->recovered=true;
  }
  if (serial_pending) {
    if (b->read_only) return K_EROFS;
    e=journal_serial_finish(f,boot);if (e) return e;
    f->recovered=true;
  }
  f->mount_generation=++f->directory_generation;
  f->mounted=true;return 0;
}
static int mount(struct k_fat *f,struct k_block *b,enum mount_mode mode,
                 struct k_fat_directory_cache *cache) {
  if (!f || !b) return K_EINVAL;
  if (f->busy || f->stream) return K_EBUSY;
  const uint64_t previous=f->directory_generation;
  if (previous>=UINT64_MAX-1) return K_ERANGE;
  memset(f,0,sizeof(*f));
  f->block=b;
  f->readonly_dirs=mode==MOUNT_READONLY_DIRS;
  f->dir_cache=f->readonly_dirs ? &f->inline_dirs : cache;
  /* Keep the previous mount epoch on both success and failure. */
  f->directory_generation=previous;
  f->busy=true;
  return done(f,load_volume(f,mode));
}
int k_fat_mount(struct k_fat *f,struct k_block *b) {
  return mount(f,b,MOUNT_NORMAL,NULL);
}

int k_fat_set_serial(struct k_fat *f,uint64_t generation,uint32_t expected,uint32_t serial) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2 || !f->boot_id_valid) return done(f,K_ENOSYS);
  if (generation!=f->mount_generation || expected!=r32(f->boot_id)) return done(f,K_ESTALE);

  unsigned char boot[512];
  error=rd(f,0,boot);
  if (error) return done(f,error);
  if (boot[38]!=0x29 || memcmp(boot+3,"BSDJRNL2",8) ||
      r32(boot+39)!=expected || k_crc32(boot,sizeof(boot))!=f->boot_crc)
    return done(f,failed(f,K_EJOURNAL));
  bool pending=false,serial_pending=false;
  error=journal_load(f,&f->redo,&pending,boot,&serial_pending);
  if (error || pending || serial_pending)
    return done(f,failed(f,error ? error:K_EJOURNAL));
  if (serial==expected) return done(f,K_OK);

  uint32_t old_crc=f->boot_crc;
  w32(boot+39,serial);
  uint32_t new_crc=k_crc32(boot,sizeof(boot));
  if (new_crc==old_crc) return done(f,K_EINVAL);
  unsigned char *p=f->scratch;
  memset(p,0,512);
  memcpy(p,"BSDFAJ2",7);
  w16(p+8,2);w16(p+10,JOURNAL_SERIAL);
  w32(p+12,old_crc);w32(p+16,new_crc);
  w32(p+20,expected);w32(p+24,serial);
  w32(p+JOURNAL_CRC,k_crc32(p,JOURNAL_CRC));
  error=wr(f,JOURNAL_LBA,p);
  if (!error) error=sync_disk(f);
  if (error) return done(f,failed(f,K_EUNCERTAIN));
  return done(f,journal_serial_finish(f,boot));
}
int k_fat_mount_journal2(struct k_fat *f,struct k_block *b) {
  return mount(f,b,MOUNT_JOURNAL2,NULL);
}
int k_fat_mount_journal2_dirs(struct k_fat *f,struct k_block *b,struct k_fat_directory_cache *cache) {
  if (!cache) return K_EINVAL;
  return mount(f,b,MOUNT_JOURNAL2,cache);
}
int k_fat_mount_readonly_dirs(struct k_fat *f,struct k_block *b) {
  if (!b || !b->read_only) return K_EINVAL;
  return mount(f,b,MOUNT_READONLY_DIRS,NULL);
}
static int create_empty_root(struct k_fat *f,unsigned i,const unsigned char key[11]) {
  unsigned char *p=f->root+i*32;memset(p,0,32);memcpy(p,key,11);p[11]=0x20;
  /* Fixed 1980-01-01 date until a clock API is available. */
  w16(p+16,0x21);w16(p+24,0x21);
  int e=root_save(f,i);if (!e) e=sync_disk(f);
  if (!e) {++f->slot_generation[i];directory_changed(f);}
  return e;
}
int k_fat_create(struct k_fat *f,const char *name) {
  int e=lock_write(f);if (e) return e;
  unsigned char key[11];e=fat_name83(name,key);if (e) return done(f,e);
  unsigned i;e=find_name(f,name,&i);if (!e) return done(f,K_EEXIST);
  if (e!=K_ENOENT) return done(f,e);
  i=vacant_root(f);
  if (i==f->root_entries) return done(f,K_ENOSPC);
  e=create_empty_root(f,i,key);
  return done(f,e);
}
int k_fat_stat_open_ref(struct k_fat *f,const char *name,uint32_t *size,bool writing,
                        struct k_fat_ref *reference) {
  int e=writing ? lock_write(f):lock(f);if (e) return e;
  unsigned i;if (!size) return done(f,K_EINVAL);
  e=file_slot(f,name,&i);
  if (!e) {
    const unsigned char *entry=file_entry(f,i);
    if (writing && ((entry[11]&1) || i>=K_FAT_ROOT_MAX)) return done(f,K_EROFS);
    *size=r32(entry+28);
    if (reference) *reference=file_reference(f,i);
  }
  return done(f,e);
}
int k_fat_stat_open(struct k_fat *f,const char *name,uint32_t *size,bool writing) {
  return k_fat_stat_open_ref(f,name,size,writing,NULL);
}
int k_fat_stat(struct k_fat *f,const char *name,uint32_t *size) {
  return k_fat_stat_open(f,name,size,false);
}
struct k_fat_time k_fat_time_from_dos(uint16_t date,uint16_t time) {
  return bsd_fat_time_decode(date,time,0);
}

static void file_info(const struct k_fat *f,unsigned i,struct k_fat_info *out) {
  const unsigned char *entry=file_entry(f,i);
  const uint32_t size=r32(entry+28);
  *out=(struct k_fat_info){
    .size=size,.allocated=(uint64_t)count_for(f,size)*f->spc*512u,
    .generation=(uint64_t)file_reference(f,i).generation+1,.index=i,.attributes=entry[11],
    .dos_modified_date=r16(entry+24),.dos_modified_time=r16(entry+22),
    .created=bsd_fat_time_decode(r16(entry+16),r16(entry+14),entry[13]),
    .modified=bsd_fat_time_decode(r16(entry+24),r16(entry+22),0),
    .accessed=bsd_fat_time_decode(r16(entry+18),0,0),
  };
}

int k_fat_stat_info(struct k_fat *f,const char *name,struct k_fat_info *out) {
  int e=lock(f);if (e) return e;
  if (!out) return done(f,K_EINVAL);
  unsigned i;
  e=file_slot(f,name,&i);if (e) return done(f,e);
  file_info(f,i,out);
  return done(f,K_OK);
}

static bool live_ref(const struct k_fat *f,const struct k_fat_ref *reference) {
  unsigned i=reference->slot;
  if (reference->volume!=f || reference->mount_generation!=f->mount_generation) return false;
  if (i>=K_FAT_ROOT_MAX)
    return f->dir_cache && i-K_FAT_ROOT_MAX<f->child_count && !reference->generation;
  const unsigned char *entry=f->root+i*32u;
  return i<f->root_entries && f->slot_generation[i]==reference->generation &&
         active(entry) && !(entry[11]&0x10);
}

static void copy_short_key(unsigned char key[11],const unsigned char *entry) {
  memcpy(key,entry,11);
  if (key[0]==5) key[0]=0xe5;
}

int k_fat_stat_ref_named(struct k_fat *f,const struct k_fat_ref *reference,struct k_fat_info *out,
                         unsigned char key[11]) {
  int e=lock(f);if (e) return e;
  if (!reference || !out) return done(f,K_EINVAL);
  if (!live_ref(f,reference)) return done(f,K_ESTALE);
  file_info(f,reference->slot,out);
  if (key) copy_short_key(key,file_entry(f,reference->slot));
  return done(f,K_OK);
}

int k_fat_stat_ref(struct k_fat *f,const struct k_fat_ref *reference,struct k_fat_info *out) {
  return k_fat_stat_ref_named(f,reference,out,NULL);
}

static uint32_t nth(struct k_fat *f,uint32_t c,uint32_t n) {
  while (n-- && cluster(f,c)) c=next(f,c);
  return c;
}
static int read_chain(struct k_fat *f,uint32_t *c,uint32_t *within,void *data,size_t n,size_t *used) {
  const uint32_t cb=(uint32_t)f->spc*512;
  while (*used<n) {
    if (!cluster(f,*c)) return failed(f,K_EIO);
    uint32_t s=cluster_sector(f,*c)+*within/512;
    int error=rd(f,s,f->scratch);if (error) return error;
    size_t take=512-*within%512;if (take>n-*used) take=n-*used;
    memcpy((unsigned char *)data+*used,f->scratch+*within%512,take);*used+=take;
    *within+=(uint32_t)take;
    if (*within==cb) {*within=0;*c=next(f,*c);}
  }
  return K_OK;
}
static int read_file_locked(struct k_fat *f,unsigned i,uint32_t offset,void *data,size_t n,size_t *used) {
  const unsigned char *entry=file_entry(f,i);uint32_t size=r32(entry+28);
  if (offset>size) return K_ERANGE;
  if (n>size-offset) n=size-offset;
  if (!n) return K_OK;
  uint32_t cb=(uint32_t)f->spc*512, logical=offset/cb, within=offset%cb;
  uint32_t c;
  if (f->stream && f->redo.index==i) {
    /* BEGIN validated and pinned the old chain. Until COMMIT both its
     * directory record and its FAT links still belong to the old file. */
    if (logical>=f->redo.count[OLD]) return failed(f,K_EIO);
    c=f->redo.clusters[OLD][logical];
  } else c=nth(f,r16(entry+26),logical);
  return read_chain(f,&c,&within,data,n,used);
}
int k_fat_read(struct k_fat *f,const char *name,uint32_t offset,void *data,size_t n,size_t *used) {
  int e=lock(f);if (e) return e;
  if (!used || (!data && n) || n>65536) return done(f,K_EINVAL);
  *used=0;unsigned i;e=file_slot(f,name,&i);if (e) return done(f,e);
  return done(f,read_file_locked(f,i,offset,data,n,used));
}
int k_fat_read_ref(struct k_fat *f,const struct k_fat_ref *reference,uint32_t offset,
                   void *data,size_t n,size_t *used) {
  int e=lock(f);if (e) return e;
  if (!reference || !used || (!data && n) || n>65536) return done(f,K_EINVAL);
  *used=0;
  if (!live_ref(f,reference)) return done(f,K_ESTALE);
  return done(f,read_file_locked(f,reference->slot,offset,data,n,used));
}
static int start_reader(struct k_fat *f,unsigned i,struct k_fat_reader *reader) {
  const unsigned char *entry=file_entry(f,i);
  *reader=(struct k_fat_reader){.volume=f,.size=r32(entry+28),.cluster=r16(entry+26)};
  f->reader=reader;
  return K_OK;
}
int k_fat_reader_open(struct k_fat *f,const char *name,struct k_fat_reader *reader) {
  if (!reader) return K_EINVAL;
  if (reader->volume) return K_EBUSY;
  int error=lock(f);if (error) return error;
  unsigned i;
  error=file_slot(f,name,&i);
  return error ? done(f,error) : start_reader(f,i,reader);
}
int k_fat_reader_open_ref(struct k_fat *f,const struct k_fat_ref *reference,struct k_fat_reader *reader) {
  if (!reader || !reference) return K_EINVAL;
  if (reader->volume) return K_EBUSY;
  int error=lock(f);if (error) return error;
  if (!live_ref(f,reference)) return done(f,K_ESTALE);
  return start_reader(f,reference->slot,reader);
}
int k_fat_reader_read(struct k_fat_reader *reader,void *data,size_t n,size_t *used) {
  if (!reader || !reader->volume || reader->volume->reader!=reader || !used || (!data && n) || n>65536)
    return K_EINVAL;
  if (reader->reading) return K_EBUSY;
  struct k_fat *f=reader->volume;
  *used=0;
  if (!f->mounted) return K_EIO;
  if (n>reader->size-reader->offset) n=reader->size-reader->offset;
  reader->reading=true;
  int error=read_chain(f,&reader->cluster,&reader->within,data,n,used);
  reader->offset+=(uint32_t)*used;
  reader->reading=false;
  return error;
}
int k_fat_reader_close(struct k_fat_reader *reader) {
  if (!reader) return K_EINVAL;
  struct k_fat *f=reader->volume;
  if (!f) return K_OK;
  if (f->reader!=reader) return K_EINVAL;
  if (reader->reading) return K_EBUSY;
  f->reader=NULL;
  *reader=(struct k_fat_reader){0};
  return done(f,K_OK);
}
/* Publish the prepared entry after writing its data and both FATs. The caller
 * holds the volume lock and supplies a private copy of the directory entry. */
static int write_entry(struct k_fat *f,unsigned i,unsigned char entry[32],uint32_t offset,
                       const void *data,size_t n) {
  int e;
  if (entry[11]&1) return K_EROFS;
  uint32_t old=r32(entry+28);if (offset>old) return K_ERANGE;
  if (!n) return K_OK;
  uint32_t end=offset+(uint32_t)n,size=end>old ? end:old;
  uint32_t have=count_for(f,old),want=count_for(f,size),free_count=0;
  for (uint32_t c=2;c<f->clusters+2;++c) if (!next(f,c)) ++free_count;
  if (want-have>free_count) return K_ENOSPC;
  uint32_t first=r16(entry+26),last=have ? nth(f,first,have-1):0;
  for (uint32_t c=2;have<want && c<f->clusters+2;++c) if (!next(f,c)) {
    memset(f->scratch,0,512);
    for (unsigned s=0;s<f->spc;++s) {e=wr(f,f->data_sector+(c-2)*f->spc+s,f->scratch);if (e) return e;}
    if (last) w16(f->fat+2*last,(uint16_t)c);else first=c;
    w16(f->fat+2*c,0xffff);last=c;++have;
  }
  uint32_t cb=(uint32_t)f->spc*512,c=nth(f,first,offset/cb),within=offset%cb;size_t used=0;
  while (used<n) {
    if (!cluster(f,c)) return failed(f,K_EIO);
    uint32_t s=f->data_sector+(c-2)*f->spc+within/512;
    e=rd(f,s,f->scratch);if (e) return e;
    size_t take=512-within%512;if (take>n-used) take=n-used;
    memcpy(f->scratch+within%512,(const unsigned char *)data+used,take);
    e=wr(f,s,f->scratch);if (e) return e;
    used+=take;within+=(uint32_t)take;if (within==cb) {within=0;c=next(f,c);}
  }
  e=fat_save(f);if (e) return e;
  w16(entry+26,(uint16_t)first);w32(entry+28,size);
  memcpy(f->root+32u*i,entry,32);
  e=root_save(f,i);if (!e) e=sync_disk(f);return e;
}
int k_fat_write(struct k_fat *f,const char *name,uint32_t offset,const void *data,size_t n) {
  int e=lock_write(f);if (e) return e;
  if ((!data && n) || n>65536 || n>UINT32_MAX-offset) return done(f,K_EINVAL);
  unsigned i;e=find(f,name,&i);if (e) return done(f,e);
  unsigned char entry[32];
  memcpy(entry,f->root+32u*i,32);
  return done(f,write_entry(f,i,entry,offset,data,n));
}
/* Replace one root file via a fresh cluster. The old data and FAT link
 * stay available until the new directory entry has reached the device.
 * The caller's synchronous volume lock hides the intermediate namespace. */
static int replace_fat_link(struct k_fat *f,uint16_t cluster_number) {
  const unsigned sector=cluster_number/256u;
  for (unsigned copy=0;copy<f->copies;++copy) {
    int error=k_block_write(f->block,f->fat_sector+copy*f->fat_sectors+sector,1,
                            f->fat+sector*512u);
    if (error) return error;
  }
  return k_block_flush(f->block);
}

static int replace_root_entry(struct k_fat *f,unsigned index) {
  int error=k_block_write(f->block,f->root_sector+index/16,1,f->root+(index/16)*512);
  return error ? error:k_block_flush(f->block);
}

static struct replace_record *journal_new_record(struct k_fat *f,unsigned index,uint16_t state) {
  struct replace_record *record=&f->redo;
  const unsigned char *entry=f->root+index*32u;
  memset(record,0,sizeof(*record));
  record->index=(uint16_t)index;
  record->state=state;
  memcpy(record->before,entry,32);
  memcpy(record->after,entry,32);
  record->root_crc=k_crc32(f->root+(index/16u)*512u,512);
  return record;
}

static int journal_plan(struct k_fat *f,unsigned index,const unsigned char *key,uint32_t size,
                        uint8_t attributes,bool deleting) {
  uint16_t state=deleting ? JOURNAL_DELETE:(size ? JOURNAL_REDO:JOURNAL_EMPTY);
  struct replace_record *record=journal_new_record(f,index,state);
  const unsigned char *entry=record->before;
  unsigned needed=count_for(f,size);
  unsigned limit=journal_chain_limit(f);
  if (needed>limit) return K_ERANGE;
  for (uint32_t c=2;cluster(f,c) && record->count[FRESH]<needed;++c)
    if (!next(f,c)) record->clusters[FRESH][record->count[FRESH]++]=(uint16_t)c;
  if (record->count[FRESH]!=needed) return K_ENOSPC;
  if (active(entry)) {
    record->count[OLD]=count_for(f,r32(entry+28));
    if (record->count[OLD]>limit) return K_ERANGE;
    uint16_t c=r16(entry+26);
    for (unsigned i=0;i<record->count[OLD];++i) {
      if (!cluster(f,c)) return K_EIO;
      record->clusters[OLD][i]=c;
      c=next(f,c);
    }
    record->old_end=c;
  }
  if (deleting) deleted_entry(record->after);
  else {
    replace_entry(record->after,key,record->clusters[FRESH][0],size);
    if (!active(entry)) record->after[11]|=attributes;
  }
  unsigned char seen[K_FAT_MAX_SECTORS/8]={0};
  for (unsigned side=0;side<2;++side) for (unsigned i=0;i<record->count[side];++i) {
    unsigned sector=record->clusters[side][i]/LINKS_PER_SECTOR;
    if (mark_once(seen,sector)) record->fat_crc[sector]=k_crc32(f->fat+sector*512u,512);
  }
  return journal_record_valid(f,record) ? K_OK:K_EIO;
}

static bool staging_io_fault(int error) {
  return error==K_EIO || error==K_ETIMEDOUT;
}

static int journal_finish(struct k_fat *f,const struct replace_record *record,bool verify,
                          bool *staging_fault) {
  int error=sync_disk(f);
  if (!error && verify) {
    /* The old file still owns its clusters, and the redo record is idle. */
    error=journal_verify_staged(f,record);
    if (error==K_EJOURNAL) error=K_EIO;
  }
  if (error) {
    if (staging_fault) *staging_fault=staging_io_fault(error);
    return error;
  }
  uint32_t body_crc=0;
  if (f->journal_version>=6) error=journal_wide_store(f,record,&body_crc);
  else if (f->journal_version>=4) error=journal_packed_store(f,record,&body_crc);
  if (error) return error;
  error=journal_store(f,record,body_crc,verify);
  if (error) return failed(f,K_EUNCERTAIN);
  journal_apply(f,record);
  error=journal_publish(f,record,verify);
  if (!error) {
    if (memcmp(record->before,record->after,11)) directory_changed(f);
    if (!active(record->before) && active(record->after)) ++f->slot_generation[record->index];
  }
  return error;
}

int k_fat_mkdir_root_with_verify(struct k_fat *f,const char *name,bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2 || !f->dir_cache) return done(f,K_EROFS);
  unsigned index;
  error=find_name(f,name,&index);
  if (!error) return done(f,K_EEXIST);
  if (error!=K_ENOENT) return done(f,error);
  index=vacant_root(f);
  if (index==f->root_entries || f->directory_sectors+f->spc>K_FAT_SUBDIR_SECTORS)
    return done(f,K_ENOSPC);
  uint32_t c=2;
  while (cluster(f,c) && next(f,c)) ++c;
  if (!cluster(f,c)) return done(f,K_ENOSPC);

  unsigned char key[11];
  error=fat_name83(name,key);
  if (error) return done(f,error);
  struct replace_record *record=journal_new_record(f,index,JOURNAL_MKDIR);
  record->clusters[FRESH][0]=(uint16_t)c;
  directory_entry(record->after,key,(uint16_t)c);
  unsigned sector=c/LINKS_PER_SECTOR;
  record->fat_crc[sector]=k_crc32(f->fat+sector*512u,512);
  if (!journal_record_valid(f,record)) return done(f,K_EIO);
  uint32_t crc=UINT32_MAX;
  for (unsigned i=0;i<f->spc;++i) {
    memset(f->scratch,0,512);
    if (!i) {
      directory_entry(f->scratch,".          ",(uint16_t)c);
      directory_entry(f->scratch+32,"..         ",0);
    }
    crc=k_crc32_update(crc,f->scratch,512);
    error=wr(f,staged_lba(f,record,i),f->scratch);
    if (error) return done(f,error);
  }
  record->stream_crc=~crc;
  error=journal_finish(f,record,verify,NULL);
  if (!error) f->directory_sectors+=f->spc;
  return done(f,error);
}
int k_fat_mkdir_root(struct k_fat *f,const char *name) {
  return k_fat_mkdir_root_with_verify(f,name,false);
}

int k_fat_rmdir_root_with_verify(struct k_fat *f,const char *name,bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2 || !f->dir_cache) return done(f,K_EROFS);
  unsigned index;
  error=find_kind(f,name,true,&index);
  if (error) return done(f,error);
  const unsigned char *entry=f->root+32u*index;
  if (entry[11]&1) return done(f,K_EROFS);
  if (directory_has_children(f,index)) return done(f,K_ENOTEMPTY);

  struct replace_record *record=journal_new_record(f,index,JOURNAL_RMDIR);
  unsigned char seen[K_FAT_MAX_SECTORS/8]={0};
  uint32_t c=r16(entry+26);
  while (c<0xfff8) {
    if (!cluster(f,c)) return done(f,K_EIO);
    if (record->count[OLD]==LEGACY_MAX_CHAIN) return done(f,K_ERANGE);
    record->clusters[OLD][record->count[OLD]++]=(uint16_t)c;
    unsigned sector=c/LINKS_PER_SECTOR;
    if (mark_once(seen,sector)) record->fat_crc[sector]=k_crc32(f->fat+sector*512u,512);
    c=next(f,c);
  }
  record->old_end=(uint16_t)c;
  deleted_entry(record->after);
  if (!journal_record_valid(f,record)) return done(f,K_EIO);
  error=journal_finish(f,record,verify,NULL);
  if (!error) f->directory_sectors-=(uint16_t)(record->count[OLD]*f->spc);
  return done(f,error);
}
int k_fat_rmdir_root(struct k_fat *f,const char *name) {
  return k_fat_rmdir_root_with_verify(f,name,false);
}

static int journal_write_sector(struct k_fat *f,unsigned i,const unsigned char *data,
                                unsigned used,uint32_t *crc) {
  memcpy(f->scratch,data,used);
  memset(f->scratch+used,0,512-used);
  if (f->journal_version>=3) *crc=k_crc32_update(*crc,f->scratch,512);
  else f->redo.data_crc[i]=k_crc32(f->scratch,512);
  return wr(f,staged_lba(f,&f->redo,i),f->scratch);
}

static int journal_replace(struct k_fat *f,unsigned index,const unsigned char *key,
                           const unsigned char *data,uint32_t size,uint8_t attributes,bool deleting,
                           bool verify,bool *staging_fault) {
  struct replace_record *record=&f->redo;
  int error=journal_plan(f,index,key,size,attributes,deleting);
  if (error) return error;
  uint32_t crc=UINT32_MAX;
  for (unsigned i=0;i*512u<size;++i) {
    unsigned n=size-i*512u;
    if (n>512) n=512;
    error=journal_write_sector(f,i,data+i*512u,n,&crc);
    if (error) {
      if (staging_fault) *staging_fault=staging_io_fault(error);
      return error;
    }
  }
  if (f->journal_version>=3) record->stream_crc=~crc;
  return journal_finish(f,record,verify,staging_fault);
}

/* Copy to a new root entry under one volume lock. Staged clusters remain
 * unallocated until the redo record commits; an interrupted verification
 * leaves the source and the destination namespace intact. */
int k_fat_copy(struct k_fat *f,const char *source,const char *destination,bool verify,
               uint32_t *checksum) {
  int error=lock_write(f);
  if (error) return error;
  if (!f->journal_version) return done(f,K_EROFS);
  unsigned src,dest;
  error=find(f,source,&src);
  if (error) return done(f,error);
  error=find_name(f,destination,&dest);
  if (error!=K_ENOENT) return done(f,error ? error:K_EEXIST);
  dest=vacant_root(f);
  if (dest==f->root_entries) return done(f,K_ENOSPC);
  const unsigned char *entry=f->root+32*src;
  uint32_t size=r32(entry+28),cluster_number=r16(entry+26),within=0;
  if (size>k_fat_replace_limit(f) || (!size && f->journal_version!=2)) return done(f,K_ERANGE);
  unsigned char key[11],sector[512];
  error=fat_name83(destination,key);
  if (!error) error=journal_plan(f,dest,key,size,0,false);
  uint32_t journal_crc=UINT32_MAX,source_crc=UINT32_MAX;
  for (uint32_t offset=0;!error && offset<size;offset+=512) {
    unsigned count=size-offset<512 ? size-offset:512;
    size_t used=0;
    error=read_chain(f,&cluster_number,&within,sector,count,&used);
    if (!error && used!=count) error=K_EIO;
    if (!error) {
      if (verify) source_crc=k_crc32_update(source_crc,sector,count);
      error=journal_write_sector(f,offset/512,sector,count,&journal_crc);
    }
  }
  if (error) return done(f,error);
  if (f->journal_version>=3) f->redo.stream_crc=~journal_crc;
  if (verify) {
    error=sync_disk(f);
    uint32_t actual=UINT32_MAX;
    for (uint32_t offset=0;!error && offset<size;offset+=512) {
      error=rd(f,staged_lba(f,&f->redo,offset/512),sector);
      if (!error) actual=k_crc32_update(actual,sector,size-offset<512 ? size-offset:512);
    }
    if (!error && actual!=source_crc) error=K_EIO;
    if (error) return done(f,error);
  }
  error=journal_finish(f,&f->redo,false,NULL);
  if (!error && verify && checksum) *checksum=~source_crc;
  return done(f,error);
}

static int replace_target(struct k_fat *f,const char *name,unsigned char key[11],unsigned *index) {
  int error=fat_name83(name,key);
  if (error) return error;
  error=find_name(f,name,index);
  if (error==K_ENOENT) {
    *index=vacant_root(f);
    return *index==f->root_entries ? K_ENOSPC:K_OK;
  }
  if (error) return error;
  const unsigned char *entry=f->root+*index*32;
  if (entry[11]&0x11) return K_EROFS;
  return r32(entry+28)>k_fat_replace_limit(f) ? K_ERANGE:K_OK;
}

int k_fat_create_prepared_with_verify(struct k_fat *f,const char *name,uint8_t attributes,
                                      struct k_fat_ref *reference,bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2) return done(f,K_EROFS);
  if (attributes&~0x27u) return done(f,K_EINVAL);
  unsigned index;
  error=find_name(f,name,&index);
  if (!error) return done(f,K_EEXIST);
  if (error!=K_ENOENT) return done(f,error);
  index=vacant_root(f);
  if (index==f->root_entries) return done(f,K_ENOSPC);
  unsigned char key[11];
  error=fat_name83(name,key);
  if (error) return done(f,error);
  error=journal_replace(f,index,key,NULL,0,attributes,false,verify,NULL);
  if (!error && reference) *reference=file_reference(f,index);
  return done(f,error);
}
int k_fat_create_prepared(struct k_fat *f,const char *name,uint8_t attributes,
                          struct k_fat_ref *reference) {
  return k_fat_create_prepared_with_verify(f,name,attributes,reference,false);
}

int k_fat_replace_ref_with_status(struct k_fat *f,const struct k_fat_ref *reference,
                                  const void *data,size_t size,bool verify,bool *staging_fault) {
  if (staging_fault) *staging_fault=false;
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2) return done(f,K_EROFS);
  if (!reference || (size && !data)) return done(f,K_EINVAL);
  if (reference->slot>=K_FAT_ROOT_MAX || !live_ref(f,reference)) return done(f,K_ESTALE);
  const unsigned char *entry=f->root+reference->slot*32u;
  if (entry[11]&1) return done(f,K_EROFS);
  if (size>K_FAT_REPLACE_MAX || r32(entry+28)>K_FAT_REPLACE_MAX) return done(f,K_ERANGE);
  return done(f,journal_replace(f,reference->slot,entry,data,(uint32_t)size,0,false,verify,staging_fault));
}

int k_fat_replace_ref(struct k_fat *f,const struct k_fat_ref *reference,const void *data,size_t size) {
  return k_fat_replace_ref_with_status(f,reference,data,size,false,NULL);
}


int k_fat_publish_new(struct k_fat *f,const char *name,const void *data,size_t size) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version<2) return done(f,K_EROFS);
  if (size && !data) return done(f,K_EINVAL);
  bool large=size>k_fat_replace_limit(f);
  if (large && (size>K_BOOT_PUBLISH_MAX || f->journal_version!=2 || !k_block_is_boot_volume(f->block)))
    return done(f,K_ERANGE);
  unsigned char key[11];
  error=fat_name83(name,key);
  if (error) return done(f,error);
  unsigned index;
  error=find_name(f,name,&index);
  if (error!=K_ENOENT) return done(f,error ? error:K_EEXIST);
  index=vacant_root(f);
  if (index==f->root_entries) return done(f,K_ENOSPC);
  if (large) {
    /* The boot module lives entirely in RAM. In-range sector writes cannot
     * fail, and the locked namespace becomes visible only on success. */
    unsigned char entry[32]={0};
    replace_entry(entry,key,0,0);
    error=write_entry(f,index,entry,0,data,size);
    if (!error) {++f->slot_generation[index];directory_changed(f);}
    return done(f,error);
  }
  if (!size && f->journal_version!=2) {
    /* Empty creation updates one root sector and leaves both FATs alone. */
    error=create_empty_root(f,index,key);
    return done(f,error ? failed(f,K_EUNCERTAIN):K_OK);
  }
  return done(f,journal_replace(f,index,key,data,(uint32_t)size,0,false,false,NULL));
}

int k_fat_replace(struct k_fat *f,const char *name,const void *data,size_t size) {
  int error=lock_write(f);
  if (error) return error;
  if ((size ? !data:f->journal_version!=2) || size>k_fat_replace_limit(f)) return done(f,K_ERANGE);
  unsigned char key[11];
  unsigned index;
  error=replace_target(f,name,key,&index);
  if (error) return done(f,error);
  if (f->journal_version) return done(f,journal_replace(f,index,key,data,(uint32_t)size,0,false,false,NULL));
  unsigned char *entry=f->root+index*32;
  bool creating=!active(entry);
  uint16_t previous=creating ? 0:r16(entry+26), previous_link=0;
  if (previous) {
    if (!cluster(f,previous)) return done(f,K_EIO);
    previous_link=next(f,previous);
    if (previous_link<0xfff8) return done(f,K_EIO);
  }
  uint32_t fresh=2;
  while (cluster(f,fresh) && next(f,fresh)) ++fresh;
  if (!cluster(f,fresh)) return done(f,K_ENOSPC);
  memset(f->scratch,0,sizeof(f->scratch));
  memcpy(f->scratch,data,size);
  error=wr(f,f->data_sector+(fresh-2)*f->spc,f->scratch);
  if (error) return done(f,error);

  unsigned char original[32];
  memcpy(original,entry,sizeof(original));
  bool changed_root=false, freed_old=false;
  w16(f->fat+2*fresh,0xffff);
  error=replace_fat_link(f,(uint16_t)fresh);
  if (!error) {
    replace_entry(entry,key,(uint16_t)fresh,(uint32_t)size);
    changed_root=true;
    error=replace_root_entry(f,index);
  }
  if (!error && previous) {
    freed_old=true;
    w16(f->fat+2*previous,0);
    error=replace_fat_link(f,previous);
  }
  if (!error) {
    if (creating) {++f->slot_generation[index];directory_changed(f);}
    return done(f,K_OK);
  }

  /* A failing request may already have written. Restore live ownership
   * first, then the root entry, then the unused replacement allocation. */
  if (freed_old) {
    w16(f->fat+2*previous,previous_link);
    if (replace_fat_link(f,previous)) return done(f,failed(f,K_EUNCERTAIN));
  }
  if (changed_root) {
    memcpy(entry,original,sizeof(original));
    if (replace_root_entry(f,index)) return done(f,failed(f,K_EUNCERTAIN));
  }
  w16(f->fat+2*fresh,0);
  if (replace_fat_link(f,(uint16_t)fresh)) return done(f,failed(f,K_EUNCERTAIN));
  return done(f,error);
}

int k_fat_replace_begin(struct k_fat *f,struct k_fat_replace_stream *stream,const char *name,size_t size) {
  if (!stream) return K_EINVAL;
  if (stream->volume) return K_EBUSY;
  int error = lock_write(f);
  if (error) return error;
  if (f->journal_version < 4) return done(f, K_ENOSYS);
  if (!size || size > k_fat_replace_limit(f)) return done(f, K_ERANGE);
  unsigned char key[11];
  unsigned index;
  error = replace_target(f, name, key, &index);
  if (!error) error = journal_plan(f, index, key, (uint32_t)size, 0, false);
  if (error) return done(f, error);
  stream->size = (uint32_t)size;
  stream->received = 0;
  stream->crc = UINT32_MAX;
  stream->volume = f;
  f->stream = stream;
  return done(f, K_OK);
}

static void detach_stream(struct k_fat_replace_stream *stream) {
  stream->volume->stream = NULL;
  stream->volume = NULL;
}

int k_fat_replace_abort(struct k_fat_replace_stream *stream) {
  if (!stream) return K_EINVAL;
  struct k_fat *f = stream->volume;
  if (!f) return K_OK;
  if (f->stream != stream) return K_EINVAL;
  if (f->busy) return K_EBUSY;
  detach_stream(stream);
  return K_OK;
}

static int lock_stream(struct k_fat_replace_stream *stream) {
  if (!stream || !stream->volume || stream->volume->stream != stream) return K_EINVAL;
  struct k_fat *f = stream->volume;
  int error = lock(f);
  if (error == K_EIO) k_fat_replace_abort(stream);
  return error;
}

static int write_stream_sector(struct k_fat_replace_stream *stream, uint32_t sector) {
  struct k_fat *f = stream->volume;
  stream->crc = k_crc32_update(stream->crc, stream->sector, sizeof(stream->sector));
  return wr(f, staged_lba(f, &f->redo, sector), stream->sector);
}

int k_fat_replace_append(struct k_fat_replace_stream *stream,uint32_t offset,const void *data,size_t size) {
  int error = lock_stream(stream);
  if (error) return error;
  struct k_fat *f = stream->volume;
  if (!data || !size || size > K_FAT_REPLACE_CHUNK_MAX || offset != stream->received)
    return done(f, K_EINVAL);
  if (size > stream->size - stream->received) return done(f, K_ERANGE);

  const unsigned char *bytes = data;
  while (size) {
    size_t within = stream->received % 512u;
    size_t take = 512u - within;
    if (take > size) take = size;
    memcpy(stream->sector + within, bytes, take);
    bytes += take;
    size -= take;
    stream->received += (uint32_t)take;
    if (within + take == 512u) {
      error = write_stream_sector(stream, stream->received / 512u - 1u);
      if (error) {
        detach_stream(stream);
        return done(f, error);
      }
    }
  }
  return done(f, K_OK);
}

int k_fat_replace_commit(struct k_fat_replace_stream *stream) {
  int error = lock_stream(stream);
  if (error) return error;
  struct k_fat *f = stream->volume;
  if (stream->received != stream->size) error = K_ERANGE;
  else if (stream->received % 512u) {
    size_t within = stream->received % 512u;
    memset(stream->sector + within, 0, 512u - within);
    error = write_stream_sector(stream, stream->received / 512u);
  }
  if (!error) {
    f->redo.stream_crc = ~stream->crc;
    error = journal_finish(f, &f->redo, false, NULL);
  }
  detach_stream(stream);
  return done(f, error);
}

static int shrink(struct k_fat *f,unsigned i,uint32_t size,bool remove) {
  unsigned char *entry=f->root+32*i;if (entry[11]&1) return K_EROFS;
  uint32_t old=r32(entry+28);if (size>old) return K_ERANGE;
  uint32_t keep=count_for(f,size),first=r16(entry+26),tail=keep ? nth(f,first,keep-1):0;
  uint32_t release=keep ? next(f,tail):first;
  w32(entry+28,size);if (!keep) w16(entry+26,0);
  if (remove) entry[0]=0xe5;
  int e=root_save(f,i);if (!e) e=sync_disk(f);if (e) return e;
  if (keep) w16(f->fat+2*tail,0xffff);
  for (uint32_t steps=0;cluster(f,release) && steps<f->clusters;++steps) {
    uint32_t n=next(f,release);w16(f->fat+2*release,0);release=n;
  }
  e=fat_save(f);
  if (!e && remove) directory_changed(f);
  return e;
}
int k_fat_truncate(struct k_fat *f,const char *name,uint32_t size) {
  int e=lock_write(f);if (e) return e;
  unsigned i;e=find(f,name,&i);if (!e) e=shrink(f,i,size,false);return done(f,e);
}
int k_fat_unlink(struct k_fat *f,const char *name) {
  int e=lock_write(f);if (e) return e;
  unsigned i;e=find(f,name,&i);if (!e) e=shrink(f,i,0,true);return done(f,e);
}
int k_fat_unlink_prepared_with_verify(struct k_fat *f,const char *name,bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2) return done(f,K_EROFS);
  unsigned index;
  error=find(f,name,&index);
  if (error) return done(f,error);
  const unsigned char *entry=f->root+32u*index;
  if (entry[11]&1) return done(f,K_EROFS);
  if (r32(entry+28)>k_fat_replace_limit(f)) return done(f,K_ERANGE);
  return done(f,journal_replace(f,index,NULL,NULL,0,0,true,verify,NULL));
}
int k_fat_unlink_prepared(struct k_fat *f,const char *name) {
  return k_fat_unlink_prepared_with_verify(f,name,false);
}
int k_fat_rename_prepared_with_verify(struct k_fat *f,const char *source,const char *target,bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2) return done(f,K_EROFS);
  unsigned index,destination;
  error=find(f,source,&index);
  if (error) return done(f,error);
  const unsigned char *entry=f->root+32u*index;
  if (entry[11]&1) return done(f,K_EROFS);
  error=find_name(f,target,&destination);
  if (!error) return done(f,index==destination ? K_OK:K_EEXIST);
  if (error!=K_ENOENT) return done(f,error);
  struct replace_record *record=journal_new_record(f,index,JOURNAL_RENAME);
  error=fat_name83(target,record->after);
  if (error) return done(f,error);
  if (!journal_record_valid(f,record)) return done(f,K_EIO);
  return done(f,journal_finish(f,record,verify,NULL));
}
int k_fat_rename_prepared(struct k_fat *f,const char *source,const char *target) {
  return k_fat_rename_prepared_with_verify(f,source,target,false);
}
int k_fat_attrs_set_prepared_with_verify(struct k_fat *f,const struct k_fat_ref *reference,
                                         uint32_t mask,uint32_t value,bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2) return done(f,K_EROFS);
  if (!reference || (mask&~0x27u) || (value&~mask)) return done(f,K_EINVAL);
  if (reference->slot>=K_FAT_ROOT_MAX || !live_ref(f,reference)) return done(f,K_ESTALE);
  unsigned index=reference->slot;
  const unsigned char *entry=f->root+32u*index;
  uint8_t attributes=(uint8_t)((entry[11]&~mask)|value);
  if (attributes==entry[11]) return done(f,K_OK);
  struct replace_record *record=journal_new_record(f,index,JOURNAL_ATTRIBUTES);
  record->after[11]=attributes;
  if (!journal_record_valid(f,record)) return done(f,K_EIO);
  return done(f,journal_finish(f,record,verify,NULL));
}
int k_fat_attrs_set_prepared(struct k_fat *f,const struct k_fat_ref *reference,
                             uint32_t mask,uint32_t value) {
  return k_fat_attrs_set_prepared_with_verify(f,reference,mask,value,false);
}
int k_fat_times_set_prepared_with_verify(struct k_fat *f,const struct k_fat_ref *reference,
                                         const struct k_fat_time stamps[3],bool verify) {
  int error=lock_write(f);
  if (error) return error;
  if (f->journal_version!=2) return done(f,K_EROFS);
  if (!reference || !stamps) return done(f,K_EINVAL);
  if (reference->slot>=K_FAT_ROOT_MAX || !live_ref(f,reference)) return done(f,K_ESTALE);
  unsigned index=reference->slot;
  struct replace_record *record=journal_new_record(f,index,JOURNAL_TIMES);
  static const uint8_t date_offset[]={16,24,18};
  for (unsigned i=0;i<3;++i) {
    if (!stamps[i].valid) {
      if (stamps[i].seconds || stamps[i].nanoseconds) return done(f,K_EINVAL);
      continue;
    }
    uint16_t date,time;
    uint8_t fraction;
    if (!bsd_fat_time_encode(&stamps[i],&date,&time,&fraction)) return done(f,K_ERANGE);
    w16(record->after+date_offset[i],date);
    if (i<2) w16(record->after+date_offset[i]-2,time);
    if (!i) record->after[13]=fraction;
  }
  if (!memcmp(record->before,record->after,32)) return done(f,K_OK);
  if (!journal_record_valid(f,record)) return done(f,K_EIO);
  return done(f,journal_finish(f,record,verify,NULL));
}
int k_fat_times_set_prepared(struct k_fat *f,const struct k_fat_ref *reference,
                             const struct k_fat_time stamps[3]) {
  return k_fat_times_set_prepared_with_verify(f,reference,stamps,false);
}
int k_fat_flush(struct k_fat *f) {
  int e=lock_write(f);if (e) return e;return done(f,sync_disk(f));
}
int k_fat_list_size(struct k_fat *f,uint32_t index,char out[13],uint32_t *size) {
  int e=lock(f);if (e) return e;
  if (!out || index>=f->root_entries) return done(f,K_ERANGE);
  unsigned char *p=f->root+index*32;
  if (!active(p) || (p[11]&0x10)) return done(f,K_ENOENT);
  fat_format_name83(p,out);
  if (size) *size=r32(p+28);
  return done(f,0);
}
int k_fat_list(struct k_fat *f,uint32_t index,char out[13]) {
  return k_fat_list_size(f,index,out,NULL);
}

int k_fat_dir_lookup(struct k_fat *f,const char *name,uint16_t *directory) {
  int e=lock(f);if (e) return e;
  if (!name || !directory) return done(f,K_EINVAL);
  unsigned slot;
  if (!*name) *directory=0;
  else {
    e=find_kind(f,name,true,&slot);
    if (e) return done(f,e);
    *directory=(uint16_t)(slot+1);
  }
  return done(f,K_OK);
}

int k_fat_dir_next_entry(struct k_fat *f,uint64_t generation,uint16_t directory,uint32_t *cursor,
                         enum k_fat_dir_mode mode,struct k_fat_dirent *out,unsigned char raw[32]) {
  int e=lock(f);if (e) return e;
  if (directory) {
    if (!f->dir_cache || directory>f->root_entries) return done(f,K_EINVAL);
    const unsigned char *entry=f->root+32u*(directory-1u);
    if (!active(entry) || !(entry[11]&0x10)) return done(f,K_EINVAL);
  }
  unsigned limit=directory ? f->child_count : f->root_entries;
  if (!cursor || !out || *cursor>limit) return done(f,K_EINVAL);
  if (generation==UINT64_MAX || generation!=f->directory_generation) return done(f,K_ESTALE);
  while (*cursor<limit) {
    unsigned i=(*cursor)++;
    if (directory && f->dir_cache->entries[i].parent!=directory-1u) continue;
    unsigned slot=directory ? K_FAT_ROOT_MAX+i : i;
    const unsigned char *entry=file_entry(f,slot);
    if (!entry[0]) break;
    if (entry[0]==0xe5 || entry[11]==0x0f || (entry[11]&0xc0)) continue;
    if ((mode==K_FAT_DIR_LABEL)!=((entry[11]&0x18)==8)) continue;
    if (mode==K_FAT_DIR_NATIVE && ((entry[11]&0x10) || !journal_key(entry))) continue;
    out->reference=file_reference(f,slot);
    out->attributes=entry[11];
    out->size=r32(entry+28);
    out->write_time=r16(entry+22);
    out->write_date=r16(entry+24);
    copy_short_key(out->short_key,entry);
    out->name_bytes=fat_format_name83(entry,out->name);
    if (raw) memcpy(raw,entry,32);
    return done(f,K_OK);
  }
  *cursor=limit;
  return done(f,K_ENOENT);
}

int k_fat_dir_next(struct k_fat *f,uint64_t generation,uint16_t directory,uint32_t *cursor,
                   enum k_fat_dir_mode mode,struct k_fat_dirent *out) {
  return k_fat_dir_next_entry(f,generation,directory,cursor,mode,out,NULL);
}

static unsigned volume_label(const unsigned char *source,char out[K_FAT_LABEL_BYTES]) {
  unsigned size=K_FAT_LABEL_BYTES;
  while (size && source[size-1]==' ') --size;
  for (unsigned i=0;i<size;++i)
    if (source[i]<' ' || source[i]>'~') return 0;
  memcpy(out,source,size);
  return size;
}

int k_fat_volume_info(struct k_fat *f,struct k_fat_volume_info *out) {
  int e=lock(f);if (e) return e;
  if (!out) return done(f,K_EINVAL);
  uint32_t available=0;
  for (uint32_t c=2;c<f->clusters+2;++c)
    available+=next(f,c)==0;
  *out=(struct k_fat_volume_info){
    .total_bytes=(uint64_t)f->total*512u,
    .free_bytes=(uint64_t)(available*f->spc)*512u,
    .data_bytes=(uint64_t)(f->clusters*f->spc)*512u,
    .mount_generation=f->mount_generation,
    .sectors_per_cluster=f->spc,
    .cluster_count=f->clusters,
    .free_clusters=available,
    .media_descriptor=f->fat[0],
    .reserved_sectors=f->fat_sector,
    .fat_copies=f->copies,
    .root_entries=f->root_entries,
    .sectors_per_fat=f->fat_sectors,
    .first_root_sector=f->root_sector,
    .first_data_sector=f->data_sector,
    .boot_id_valid=f->boot_id_valid,
  };
  if (out->boot_id_valid) memcpy(out->boot_id,f->boot_id,sizeof(out->boot_id));
  for (unsigned i=0;i<f->root_entries;++i) {
    const unsigned char *entry=f->root+i*32u;
    if (!entry[0]) break;
    if (entry[0]==0xe5 || (entry[11]&0x18)!=8 || entry[11]==0x0f) continue;
    out->label_bytes=volume_label(entry,out->label);
    if (out->label_bytes) return done(f,K_OK);
  }
  out->label_bytes=volume_label(f->boot_label,out->label);
  return done(f,K_OK);
}

int k_fat_unmount(struct k_fat *f) {
  int e=lock(f);if (e) return e;
  if (f->stream) return done(f,K_EBUSY);
  e=f->block->read_only ? 0:sync_disk(f);f->mounted=false;return done(f,e);
}
