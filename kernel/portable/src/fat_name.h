/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_FAT_NAME_H
#define BSD_FAT_NAME_H

#include <bsd/storage.h>
#include <string.h>

static inline bool fat_has_char(unsigned char c,const char *set) {
  for (; *set; ++set)
    if (c == (unsigned char)*set) return true;
  return false;
}

static inline int fat_name83_ascii(const char *name,bool extended,unsigned char out[11]) {
  if (!name || !*name) return K_EINVAL;
  memset(out,' ',11);size_t part=0,at=0;
  for (size_t i=0;i<13;++i) {
    unsigned char c=(unsigned char)name[i];
    if (!c) return at ? 0:K_EINVAL;
    if (c=='.') {if (part || !at) return K_EINVAL;part=1;at=0;continue;}
    if (c>='a' && c<='z') c=(unsigned char)(c-'a'+'A');
    if (!((c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='$' || c=='~' ||
          (extended && fat_has_char(c,"!#%&'()@^`{}")))) return K_EINVAL;
    if (at>=(part ? 3u:8u)) return K_EINVAL;
    out[(part ? 8:0)+at++]=c;
  }
  return K_EINVAL;
}

static inline int fat_name83(const char *name,unsigned char out[11]) {
  return fat_name83_ascii(name,false,out);
}

static inline unsigned fat_format_name83(const unsigned char key[11],char name[13]) {
  unsigned end=0;
  for (unsigned i=0;i<8 && key[i]!=' ';++i) name[end++]=(char)key[i];
  if (key[8]!=' ') {
    name[end++]='.';
    for (unsigned i=8;i<11 && key[i]!=' ';++i) name[end++]=(char)key[i];
  }
  name[end]=0;
  return end;
}
#endif
