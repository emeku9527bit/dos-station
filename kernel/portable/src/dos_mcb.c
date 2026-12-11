/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/dos_mcb.h>
#include <string.h>

static uint32_t end_of(const struct bsd_dos_mcb_block *block)
{
    return (uint32_t)block->segment + block->paragraphs;
}

bool bsd_dos_mcb_valid(const struct bsd_dos_mcb_arena *arena)
{
    if (!arena || !arena->psp || arena->limit <= arena->psp || !arena->count ||
        arena->count > BSD_DOS_MCB_MAX || arena->blocks[0].segment != arena->psp ||
        !arena->blocks[0].owned || arena->blocks[0].paragraphs < 16) return false;
    for (unsigned i = 0; i < arena->count; ++i) {
        uint32_t end = end_of(&arena->blocks[i]);
        if (end > arena->limit) return false;
        if (i + 1 == arena->count) return end == arena->limit;
        if (end >= arena->limit || arena->blocks[i + 1].segment != end + 1) return false;
    }
    return false;
}

bool bsd_dos_mcb_init(struct bsd_dos_mcb_arena *arena, uint16_t psp, uint16_t limit)
{
    if (!arena || !psp || (uint32_t)psp + 16 > limit) return false;
    memset(arena, 0, sizeof(*arena));
    arena->psp = psp;
    arena->limit = limit;
    arena->count = 1;
    arena->blocks[0] = (struct bsd_dos_mcb_block){psp, (uint16_t)(limit - psp), true};
    return true;
}

static void insert_after(struct bsd_dos_mcb_arena *arena, unsigned index,
                         struct bsd_dos_mcb_block value)
{
    memmove(&arena->blocks[index + 2], &arena->blocks[index + 1],
            (arena->count - index - 1) * sizeof(arena->blocks[0]));
    arena->blocks[index + 1] = value;
    ++arena->count;
}

static void remove_at(struct bsd_dos_mcb_arena *arena, unsigned index)
{
    memmove(&arena->blocks[index], &arena->blocks[index + 1],
            (arena->count - index - 1) * sizeof(arena->blocks[0]));
    --arena->count;
}

int bsd_dos_mcb_allocate(struct bsd_dos_mcb_arena *arena, uint16_t paragraphs,
                         uint16_t strategy, uint16_t *segment, uint16_t *largest)
{
    if (!bsd_dos_mcb_valid(arena)) return BSD_DOS_MCB_DESTROYED;
    if (!segment || !largest || strategy > 2) return BSD_DOS_MCB_BAD_FUNCTION;
    unsigned selected = BSD_DOS_MCB_MAX;
    uint16_t maximum = 0;
    for (unsigned i = 0; i < arena->count; ++i) {
        struct bsd_dos_mcb_block block = arena->blocks[i];
        if (block.owned) continue;
        if (block.paragraphs > maximum) maximum = block.paragraphs;
        if (block.paragraphs < paragraphs ||
            (arena->count == BSD_DOS_MCB_MAX && block.paragraphs != paragraphs)) continue;
        if (strategy == 1 && selected != BSD_DOS_MCB_MAX &&
            arena->blocks[selected].paragraphs <= block.paragraphs) continue;
        selected = i;
        if (!strategy) break;
    }
    if (selected == BSD_DOS_MCB_MAX) {
        *largest = maximum;
        return BSD_DOS_MCB_NO_MEMORY;
    }
    struct bsd_dos_mcb_block block = arena->blocks[selected];
    if (strategy == 2 && block.paragraphs > paragraphs) {
        uint16_t start = (uint16_t)(end_of(&block) - paragraphs);
        arena->blocks[selected].paragraphs = start - block.segment - 1;
        insert_after(arena, selected, (struct bsd_dos_mcb_block){start, paragraphs, true});
        *segment = start;
    } else {
        if (block.paragraphs > paragraphs) {
            uint16_t end = block.segment + paragraphs;
            insert_after(arena, selected, (struct bsd_dos_mcb_block){
                (uint16_t)(end + 1), (uint16_t)(end_of(&block) - end - 1), false});
        }
        arena->blocks[selected].paragraphs = paragraphs;
        arena->blocks[selected].owned = true;
        *segment = block.segment;
    }
    return 0;
}

static unsigned owner_index(const struct bsd_dos_mcb_arena *arena, uint16_t segment)
{
    for (unsigned i = 0; i < arena->count; ++i)
        if (arena->blocks[i].segment == segment && arena->blocks[i].owned) return i;
    return BSD_DOS_MCB_MAX;
}

int bsd_dos_mcb_free(struct bsd_dos_mcb_arena *arena, uint16_t segment)
{
    if (!bsd_dos_mcb_valid(arena)) return BSD_DOS_MCB_DESTROYED;
    unsigned index = owner_index(arena, segment);
    if (!index || index == BSD_DOS_MCB_MAX) return BSD_DOS_MCB_INVALID;
    arena->blocks[index].owned = false;
    if (!arena->blocks[index - 1].owned) {
        arena->blocks[index - 1].paragraphs = end_of(&arena->blocks[index]) - arena->blocks[index - 1].segment;
        remove_at(arena, index--);
    }
    if (index + 1 < arena->count && !arena->blocks[index + 1].owned) {
        arena->blocks[index].paragraphs = end_of(&arena->blocks[index + 1]) - arena->blocks[index].segment;
        remove_at(arena, index + 1);
    }
    return 0;
}

int bsd_dos_mcb_resize(struct bsd_dos_mcb_arena *arena, uint16_t segment,
                       uint16_t paragraphs, uint16_t *largest, bool *changed)
{
    if (!bsd_dos_mcb_valid(arena)) return BSD_DOS_MCB_DESTROYED;
    if (!largest || !changed) return BSD_DOS_MCB_BAD_FUNCTION;
    *changed = false;
    unsigned index = owner_index(arena, segment);
    if (index == BSD_DOS_MCB_MAX) return BSD_DOS_MCB_INVALID;
    struct bsd_dos_mcb_block block = arena->blocks[index];
    if (paragraphs == block.paragraphs) return 0;
    bool next = index + 1 < arena->count && !arena->blocks[index + 1].owned;
    uint32_t limit = next ? end_of(&arena->blocks[index + 1]) : end_of(&block);
    uint16_t capacity = (uint16_t)(limit - segment);
    if (!index && paragraphs < 16) {
        *largest = capacity;
        return BSD_DOS_MCB_NO_MEMORY;
    }
    if (paragraphs > capacity) {
        if (next) {
            arena->blocks[index].paragraphs = capacity;
            remove_at(arena, index + 1);
            *changed = true;
        }
        *largest = capacity;
        return BSD_DOS_MCB_NO_MEMORY;
    }
    uint32_t end = (uint32_t)segment + paragraphs;
    if (end < limit && !next && arena->count == BSD_DOS_MCB_MAX) {
        *largest = capacity;
        return BSD_DOS_MCB_NO_MEMORY;
    }
    arena->blocks[index].paragraphs = paragraphs;
    if (end == limit) {
        if (next) remove_at(arena, index + 1);
    } else {
        struct bsd_dos_mcb_block remainder = {
            (uint16_t)(end + 1), (uint16_t)(limit - end - 1), false};
        if (next) arena->blocks[index + 1] = remainder;
        else insert_after(arena, index, remainder);
    }
    *changed = true;
    return 0;
}

static bool projection_ok(const struct bsd_dos_mcb_arena *arena, const void *first_header,
                          const void *bytes, size_t size)
{
    return bsd_dos_mcb_valid(arena) && first_header && bytes &&
           size >= (size_t)(arena->limit - arena->psp) * 16;
}

static size_t header_offset(const struct bsd_dos_mcb_arena *arena, unsigned index)
{
    return (size_t)(arena->blocks[index].segment - arena->psp - 1) * 16;
}

bool bsd_dos_mcb_check(const struct bsd_dos_mcb_arena *arena,
                       const unsigned char first_header[16],
                       const unsigned char *bytes, size_t size)
{
    if (!projection_ok(arena, first_header, bytes, size)) return false;
    for (unsigned i = 0; i < arena->count; ++i) {
        const unsigned char *header = i ? bytes + header_offset(arena, i) : first_header;
        uint16_t owner = arena->blocks[i].owned ? arena->psp : 0;
        uint16_t paragraphs = arena->blocks[i].paragraphs;
        if (header[0] != (i + 1 == arena->count ? 'Z' : 'M') ||
            header[1] != (unsigned char)owner || header[2] != owner >> 8 ||
            header[3] != (unsigned char)paragraphs || header[4] != paragraphs >> 8) return false;
    }
    return true;
}

bool bsd_dos_mcb_publish(const struct bsd_dos_mcb_arena *arena,
                         unsigned char first_header[16], unsigned char *bytes, size_t size)
{
    if (!projection_ok(arena, first_header, bytes, size)) return false;
    for (unsigned i = 0; i < arena->count; ++i) {
        unsigned char *header = i ? bytes + header_offset(arena, i) : first_header;
        uint16_t owner = arena->blocks[i].owned ? arena->psp : 0;
        memset(header, 0, 16);
        header[0] = i + 1 == arena->count ? 'Z' : 'M';
        header[1] = (unsigned char)owner;
        header[2] = (unsigned char)(owner >> 8);
        header[3] = (unsigned char)arena->blocks[i].paragraphs;
        header[4] = (unsigned char)(arena->blocks[i].paragraphs >> 8);
    }
    uint16_t end = (uint16_t)end_of(&arena->blocks[0]);
    bytes[2] = (unsigned char)end;
    bytes[3] = (unsigned char)(end >> 8);
    return true;
}
