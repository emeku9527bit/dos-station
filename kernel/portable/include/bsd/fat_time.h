/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_FAT_TIME_H
#define BSD_FAT_TIME_H
#include <stdbool.h>
#include <stdint.h>

struct k_fat_time {
  int64_t seconds;
  uint32_t nanoseconds;
  bool valid;
};

static inline bool bsd_fat_leap(unsigned year) {
  return year%4==0 && (year%100!=0 || year%400==0);
}

static inline unsigned bsd_fat_month_days(unsigned year,unsigned month) {
  static const uint8_t days_in_month[]={31,28,31,30,31,30,31,31,30,31,30,31};
  return days_in_month[month-1]+(month==2 && bsd_fat_leap(year));
}

/* Express FAT's civil date as nominal seconds from 1970-01-01. No zone is
 * stored in FAT16, so callers must not interpret this value as UTC. */
static inline struct k_fat_time bsd_fat_time_decode(uint16_t date,uint16_t time,unsigned hundredths) {
  unsigned year=1980u+(date>>9),month=(date>>5)&15u,day=date&31u;
  unsigned hour=time>>11,minute=(time>>5)&63u,second=2u*(time&31u);
  if (!month || month>12 || !day || hour>23 || minute>59 || second>58 || hundredths>199)
    return (struct k_fat_time){0};
  if (day>bsd_fat_month_days(year,month))
    return (struct k_fat_time){0};
  unsigned days=day-1;
  for (unsigned y=1970;y<year;++y) days+=365u+bsd_fat_leap(y);
  for (unsigned m=1;m<month;++m) days+=bsd_fat_month_days(year,m);
  int64_t seconds=(int64_t)days*86400+hour*3600u+minute*60u+second+hundredths/100u;
  return (struct k_fat_time){seconds,(hundredths%100u)*10000000u,true};
}

static inline bool bsd_fat_time_encode(const struct k_fat_time *stamp,uint16_t *date,uint16_t *time,uint8_t *fraction) {
  /* The 1980–2107 FAT epoch span fits in unsigned 32-bit seconds. */
  if (stamp->seconds<INT64_C(315532800) || stamp->seconds>=INT64_C(4354819200) ||
      stamp->nanoseconds>=1000000000u) return false;
  uint32_t seconds=(uint32_t)(stamp->seconds-INT64_C(315532800));
  unsigned days=seconds/86400u;
  unsigned year=1980,month=1;
  while (days>=365u+bsd_fat_leap(year)) {days-=365u+bsd_fat_leap(year);++year;}
  while (days>=bsd_fat_month_days(year,month)) {days-=bsd_fat_month_days(year,month);++month;}
  *date=(uint16_t)(((year-1980u)<<9)|(month<<5)|(days+1));
  unsigned day_time=seconds%86400u;
  *time=(uint16_t)(((day_time/3600u)<<11)|(((day_time/60u)%60u)<<5)|((day_time%60u)/2));
  *fraction=(uint8_t)((day_time%2u)*100u+stamp->nanoseconds/10000000u);
  return true;
}

#endif
