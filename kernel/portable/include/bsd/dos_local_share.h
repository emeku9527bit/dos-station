/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DOS_LOCAL_SHARE_H
#define BSD_DOS_LOCAL_SHARE_H

enum { DOS_SHARE_ALLOW, DOS_SHARE_DENY, DOS_SHARE_CRITICAL };

/* Both callers validate the requested access mode before admission. Classic16
 * also uses access 4 for a reader that leaves the last-access date alone. */
static unsigned dos_local_share(unsigned old, unsigned requested, unsigned readonly)
{
    static const unsigned char access[3] = {1, 2, 3};
    static const unsigned char deny[5] = {0, 3, 2, 1, 0};
    unsigned old_share = (old >> 4) & 7, new_share = (requested >> 4) & 7;
    unsigned old_access = old & 3, new_access = requested & 3;
    if (old_share > 4 || new_share > 4 || old_access > 2 || new_access > 2)
        return DOS_SHARE_DENY;
    if (!old_share || !new_share) {
        unsigned explicit_share = old_share | new_share;
        if (!explicit_share ||
            (!old_access && !new_access && readonly &&
             (explicit_share == 2 || explicit_share == 4)))
            return DOS_SHARE_ALLOW;
        return old_share ? DOS_SHARE_CRITICAL : DOS_SHARE_DENY;
    }
    if ((deny[old_share] & access[new_access]) || (deny[new_share] & access[old_access]))
        return DOS_SHARE_DENY;
    return DOS_SHARE_ALLOW;
}
#endif
