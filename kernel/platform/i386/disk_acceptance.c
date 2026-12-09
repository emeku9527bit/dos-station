/* SPDX-License-Identifier: BSD-2-Clause */
#include "launch.h"
#include "../x86/ahci.h"

static void number(const struct k_hal *hal,const char *label,uint32_t value)
{
    k_log(hal,label);
    k_log_hex(hal,value);
}
static void command(const struct k_hal *hal,const struct k32_launch_request *request)
{
    struct k32_launch_result r;
    int e = k32_launch(request,&r);
    k_log(hal,"B: launch ");
    k_log(hal,request->path);
    number(hal," setup=",e);
    number(hal," reason=",r.reason);
    number(hal," status=",r.status);
    number(hal," cs=",r.cs);
    number(hal," vector=",r.vector);
    number(hal," fault_error=",r.error);
    number(hal," cr2=",r.cr2);
    number(hal," eip=",r.eip);
    number(hal," irq=",r.delivered);
    k_log(hal,"\n");
}
int k32_disk_acceptance(struct k_pmm *pmm,const struct k_hal *hal)
{
    const uint32_t before = pmm->available;
    struct k_block *disk;
    int e = ahci_storage(pmm,hal,true,&disk);
    if (!e) e = k32_volume_init(pmm,hal,disk);
    number(hal,"B: mount=",e);
    number(hal," dma_pages=",ahci_stats()->dma_pages);
    number(hal," storage_pages=",before-pmm->available);
    number(hal," baseline=",pmm->available);
    k_log(hal,"\n");
    const uint32_t baseline = pmm->available;
    const struct k32_arg args[] = {{(const unsigned char *)"one two",7},{NULL,0}};
    const struct k32_arg fault = {(const unsigned char *)"!",1}, spin = {(const unsigned char *)"~",1};
    const struct k32_arg invalid = {(const unsigned char *)"a\0b",3};
    const struct k32_arg illegal = {(const unsigned char *)"?",1}, mmio = {(const unsigned char *)"@",1};
    struct k32_launch_request normal = {"B:\\ARGS.ELF",K32_STARTUP_V1,args,2,64};
    command(hal,&normal);
    if (!e) {
        const struct k32_launch_request cases[] = {
            {"B:\\NO.ELF",K32_STARTUP_V1,NULL,0,64},
            {"B:\\BAD.ELF",K32_STARTUP_V1,NULL,0,64},
            {"B:\\SHORT.ELF",K32_STARTUP_V1,NULL,0,64},
            {"B:\\BIG.ELF",K32_STARTUP_V1,NULL,0,64},
            {"B:\\RUN.ELF",K32_STARTUP_V1,&invalid,1,64},
            {"B:\\RUN.ELF",K32_LEGACY,args,2,64},
            {"B:\\RUN.ELF",K32_STARTUP_V1,&fault,1,64},
            {"B:\\RUN.ELF",K32_STARTUP_V1,&spin,1,3},
            {"B:\\RUN.ELF",K32_STARTUP_V1,&illegal,1,64},
            {"B:\\RUN.ELF",K32_STARTUP_V1,&mmio,1,64},
            {"B:\\LEGACY.ELF",K32_LEGACY,NULL,0,64},
            {"B:\\SECOND.ELF",K32_STARTUP_V1,NULL,0,64},
        };
        for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
            command(hal,&cases[i]);
            normal.argc = i % 3;
            command(hal,&normal);
        }
        if (ahci_stats()->quarantined) {
            for (unsigned i = 0; i < 4; ++i) command(hal,&normal);
        } else {
            /* Exhaust snapshot allocation, then leave room for the snapshot
               and force a partial image-load rollback. */
            for (unsigned remaining = 0; remaining <= 3; remaining += 3) {
                uint64_t held;
                size_t pages = pmm->available-remaining;
                if (k_pages_alloc(pmm,pages,&held)) return K_EFAULT;
                command(hal,&normal);
                if (k_pages_free(pmm,held,pages)) return K_EFAULT;
                command(hal,&normal);
            }
        }
    } else if (ahci_stats()->quarantined) {
        if (ahci_storage(pmm,hal,true,&disk) != K_EIO) return K_EFAULT;
    }
    const struct ahci_stats *stats = ahci_stats();
    number(hal,"B: reads=",stats->reads);
    number(hal," writes=",stats->writes);
    number(hal," flushes=",stats->flushes);
    number(hal," quarantined=",stats->quarantined);
    number(hal," available=",pmm->available);
    k_log(hal,"\n");
    return pmm->available == baseline && !stats->writes && !stats->flushes ? K_OK : K_EFAULT;
}
