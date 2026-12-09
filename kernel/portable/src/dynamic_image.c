/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/elf_launch.h>
#include <string.h>
#include "image_internal.h"
#ifdef BSD_RUNTIME_SO
#include "plan.h"
#endif

enum {
  ET_EXEC = 2, ET_DYN = 3, EM_386 = 3, EM_X86_64 = 62,
  PT_LOAD = 1, PT_DYNAMIC = 2, PT_GNU_STACK = 0x6474e551,
  DT_NULL = 0, DT_NEEDED = 1, DT_PLTRELSZ = 2, DT_PLTGOT = 3,
  DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7, DT_RELASZ = 8, DT_RELAENT = 9,
  DT_STRSZ = 10, DT_SYMENT = 11, DT_SONAME = 14, DT_REL = 17, DT_RELSZ = 18, DT_RELENT = 19,
  DT_PLTREL = 20, DT_DEBUG = 21, DT_JMPREL = 23, DT_BIND_NOW = 24, RELCOUNT_SLOT = 25,
  DT_FLAGS = 30, FLAGS_1_SLOT = 31,
  DT_RELACOUNT = 0x6ffffff9, DT_RELCOUNT = 0x6ffffffa, DT_FLAGS_1 = 0x6ffffffb,
  ELF_GLOBAL_OBJECT = 0x11, ELF_GLOBAL_FUNC = 0x12,
  ELF_GLOB_DAT = 6, ELF_JUMP_SLOT = 7, ELF_RELATIVE = 8,
  MAX_PROGRAM_HEADERS = 16, MAX_SYMBOLS = 128, MAX_IMPORT_RELOCS = 64, MAX_DATA_RELOCS = 64,
  MAX_DYNAMIC_ENTRIES = 64, ELF32_HEADER_SIZE = 52, ELF32_PROGRAM_SIZE = 32,
  ELF32_DYNAMIC_SIZE = 8
};

struct elf_encoding {
  unsigned word, symbol_size, relocation_size, relocation_tag;
};
#if !defined(BSD_RUNTIME_SO) || defined(BSD_SO_NATIVE32)
static const struct elf_encoding elf32 = {4, 16, 8, DT_REL};
#endif
#ifndef K32_DISK
static const struct elf_encoding elf64 = {8, 24, 24, DT_RELA};
#endif

/* Normalized ELF32 headers or numeric output of elf/native64-bridge.rs.
 * The complete file stays in immutable staging through preparation. */
struct elf_program_header {
  uint32_t kind, flags;
  uint64_t offset, address, file_size, memory_size, alignment;
};
struct elf_headers {
  uint64_t entry;
  uint32_t kind, count, dynamic_count, syscall_abi;
  struct elf_program_header programs[MAX_PROGRAM_HEADERS];
};
#ifndef K32_DISK
_Static_assert(sizeof(struct elf_program_header) == 48 &&
               offsetof(struct elf_headers, syscall_abi) == 20 &&
               offsetof(struct elf_headers, programs) == 24 &&
               sizeof(struct elf_headers) == 792, "Native64 ELF bridge layout");
extern bool bsd_elf64_inspect(const unsigned char *, size_t, bool root, struct elf_headers *);
#endif
_Static_assert(K_ELF_STAGING_LIMIT >= K_ELF_FILE_LIMIT && K_ELF_STAGING_LIMIT % K_PAGE_SIZE == 0,
               "ELF staging limit in whole pages");

struct load_window {
  uint64_t start, end, next;
  size_t pages_left, spans_left;
};
struct native_object {
  struct k_elf_file file;
  const struct elf_encoding *encoding;
  struct image_segment segments[MAX_PROGRAM_HEADERS];
  size_t segment_count;
  uint64_t bias;
  const char *name;
  const char *needed[K_ELF_MAX_DIRECT_LIBRARIES];
  size_t dependencies[K_ELF_MAX_DIRECT_LIBRARIES];
  size_t dependency_count, dependency_height;
  bool active;
  const unsigned char *strings, *symbols, *plt_relocs, *data_relocs;
  size_t string_size, symbol_count, plt_count, data_count;
#ifdef BSD_RUNTIME_SO
  uint64_t strings_at, symbols_at;
#endif
  uint64_t got;
  uint64_t targets[MAX_IMPORT_RELOCS];
};
struct native_graph {
  struct native_object objects[1 + K_ELF_MAX_LIBRARIES];
  size_t object_count, staging_left, first_library;
  uint8_t syscall_abi;
  struct load_window window;
  const struct k_elf_source *source;
  struct k_elf_link_error *diagnostic;
};
struct dynamic_fields {
  uint64_t values[32];
  uint32_t present;
  uint64_t needed[K_ELF_MAX_DIRECT_LIBRARIES];
  size_t needed_count;
  uint8_t syscall_abi;
};

#if !defined(BSD_RUNTIME_SO) || defined(BSD_SO_NATIVE32)
static bool inspect32(const struct k_elf_file *file, bool allow_v2, struct elf_headers *out) {
  const unsigned char *b = file->data;
  if (!b || file->size < ELF32_HEADER_SIZE || memcmp(b, "\177ELF\1\1\1\265", 8) ||
      (b[8] != 1 && !(b[8] == 2 && allow_v2)) ||
      elf_u16(b + 18) != EM_386 || elf_u32(b + 20) != 1 || elf_u32(b + 36) ||
      elf_u16(b + 40) != ELF32_HEADER_SIZE || elf_u16(b + 42) != ELF32_PROGRAM_SIZE)
    return false;
  uint32_t offset = elf_u32(b + 28), count = elf_u16(b + 44);
  if (!count || count > MAX_PROGRAM_HEADERS || offset < ELF32_HEADER_SIZE ||
      offset > file->size || count * ELF32_PROGRAM_SIZE > file->size - offset)
    return false;
  out->entry = elf_u32(b + 24);
  out->kind = elf_u16(b + 16);
  out->count = count;
  out->dynamic_count = 0;
  out->syscall_abi = b[8];
  const unsigned char *p = b + offset;
  for (uint32_t i = 0; i < count; ++i, p += ELF32_PROGRAM_SIZE) {
    struct elf_program_header *h = &out->programs[i];
    *h = (struct elf_program_header){
      elf_u32(p), elf_u32(p + 24), elf_u32(p + 4), elf_u32(p + 8),
      elf_u32(p + 16), elf_u32(p + 20), elf_u32(p + 28)
    };
    if (h->kind != PT_LOAD && h->kind != PT_DYNAMIC) continue;
    if (h->offset > file->size || h->file_size > file->size - h->offset ||
        h->file_size > h->memory_size || h->address + h->memory_size > (UINT64_C(1) << 32) ||
        (h->alignment > 1 && ((h->alignment & (h->alignment - 1)) ||
                             ((h->address ^ h->offset) & (h->alignment - 1)))))
      return false;
    if (h->kind == PT_LOAD) continue;
    if (out->dynamic_count || !h->file_size || h->file_size % ELF32_DYNAMIC_SIZE ||
        h->file_size > ELF32_DYNAMIC_SIZE * MAX_DYNAMIC_ENTRIES)
      return false;
    const unsigned char *table = b + h->offset;
    for (uint32_t entry = 0; entry < (uint32_t)h->file_size; entry += ELF32_DYNAMIC_SIZE) {
      if (elf_u32(table + entry)) continue;
      out->dynamic_count = entry / ELF32_DYNAMIC_SIZE + 1;
      break;
    }
    if (!out->dynamic_count) return false;
  }
  return !out->dynamic_count || !k_elf32_sections(b, file->size, false);
}
#endif

static bool inspect_object(const struct k_elf_file *file, const struct elf_encoding *encoding,
                           bool root, bool allow_v2, struct elf_headers *out) {
#ifndef K32_DISK
  if (encoding == &elf64) return bsd_elf64_inspect(file->data, file->size, root, out);
#else
  (void)encoding;
  (void)root;
#endif
#if defined(BSD_RUNTIME_SO) && !defined(BSD_SO_NATIVE32)
  (void)allow_v2;
  return false;
#else
  return inspect32(file, allow_v2, out);
#endif
}

static uint64_t elf_word(const unsigned char *p, unsigned word) {
  return word == 4 ? elf_u32(p) : elf_u64(p);
}

struct elf_symbol {
  uint64_t value, size;
  uint32_t name;
  uint16_t section;
  uint8_t info, other;
};

static struct elf_symbol read_symbol(const struct native_object *object, size_t index) {
  const unsigned char *p = object->symbols + index * object->encoding->symbol_size;
  if (object->encoding->word == 4)
    return (struct elf_symbol){elf_u32(p + 4), elf_u32(p + 8), elf_u32(p),
                               elf_u16(p + 14), p[12], p[13]};
  return (struct elf_symbol){elf_u64(p + 8), elf_u64(p + 16), elf_u32(p),
                             elf_u16(p + 6), p[4], p[5]};
}

static bool fits(uint64_t address, uint64_t length, uint64_t start, uint64_t size) {
  return address >= start && address - start <= size && length <= size - (address - start);
}

static bool overlaps(uint64_t start, uint64_t size, uint64_t other, uint64_t other_size) {
  return size && other_size && (start <= other ? other - start < size : start - other < other_size);
}

static const struct image_segment *load_segment(const struct native_object *object, uint64_t address,
                                                uint64_t length, uint32_t required, uint32_t forbidden,
                                                bool file_backed) {
  if (address > UINT64_MAX - object->bias) return 0;
  address += object->bias;
  for (size_t i = 0; i < object->segment_count; ++i) {
    const struct image_segment *s = &object->segments[i];
    if ((s->flags & required) == required && !(s->flags & forbidden) &&
        fits(address, length, s->address, file_backed ? s->filesz : s->memsz)) return s;
  }
  return 0;
}

static const unsigned char *file_bytes(const struct native_object *object, uint64_t address,
                                       uint64_t length, uint32_t required, uint32_t forbidden) {
  const struct image_segment *s = load_segment(object, address, length, required, forbidden, true);
  return s ? object->file.data + s->offset + (address + object->bias - s->address) : 0;
}

static int plan_segments(struct native_object *object, const struct elf_headers *headers,
                         struct load_window *window, const struct elf_program_header **dynamic) {
  uint64_t last = window->next;
  if (headers->kind == ET_DYN) object->bias = last;
  for (size_t i = 0; i < headers->count; ++i) {
    const struct elf_program_header *p = &headers->programs[i];
    if (p->kind == PT_DYNAMIC) { *dynamic = p; continue; }
    if (p->kind == PT_GNU_STACK && p->flags == (ELF_R | ELF_W)) continue;
    if (p->kind != PT_LOAD) return K_ENOSYS;
    if (!p->memory_size || p->memory_size > UINT64_MAX - (K_PAGE_SIZE - 1) ||
        p->address > UINT64_MAX - object->bias || p->address % K_PAGE_SIZE ||
        p->flags & ~(ELF_R | ELF_W | ELF_X) || !(p->flags & ELF_R) ||
        (p->flags & (ELF_W | ELF_X)) == (ELF_W | ELF_X) ||
        p->alignment > K_PAGE_SIZE) return K_EINVAL;
    uint64_t start = object->bias + p->address;
    if (!fits(start, p->memory_size, window->start, window->end - window->start)) return K_EINVAL;
    uint64_t rounded = (p->memory_size + K_PAGE_SIZE - 1) & ~(uint64_t)(K_PAGE_SIZE - 1);
    if (rounded > window->end - start) return K_EINVAL;
    for (size_t j = 0; j < object->segment_count; ++j) {
      const struct image_segment *old = &object->segments[j];
      if (start < old->address + old->rounded && old->address < start + rounded) return K_EINVAL;
    }
    if (rounded / K_PAGE_SIZE > window->pages_left || !window->spans_left) return K_ENOMEM;
    window->pages_left -= (size_t)(rounded / K_PAGE_SIZE);
    --window->spans_left;
    object->segments[object->segment_count++] = (struct image_segment){
      start, p->offset, p->file_size, p->memory_size, rounded, p->flags
    };
    if (start + rounded > last) last = start + rounded;
  }
  const struct elf_program_header *table = *dynamic;
  if (!table || table->file_size != table->memory_size || table->flags != (ELF_R | ELF_W) ||
      file_bytes(object, table->address, table->file_size, ELF_R | ELF_W, ELF_X) !=
      object->file.data + table->offset) return K_EINVAL;
  if (headers->kind == ET_EXEC && !file_bytes(object, headers->entry, 1, ELF_X, ELF_W))
    return K_EINVAL;
  window->next = last;
  return K_OK;
}

static int read_dynamic(const unsigned char *entry, size_t count, unsigned word, bool library,
                        struct dynamic_fields *fields) {
  for (size_t i = 0; i < count; ++i, entry += 2 * word) {
    uint64_t tag = elf_word(entry, word), value = elf_word(entry + word, word);
    switch (tag) {
      case DT_NULL:
        return value ? K_EINVAL : K_OK;
      case DT_NEEDED:
        if (fields->needed_count == K_ELF_MAX_DIRECT_LIBRARIES) return K_ERANGE;
        fields->needed[fields->needed_count++] = value;
        continue;
      case DT_HASH: case DT_STRTAB: case DT_SYMTAB: case DT_STRSZ: case DT_SYMENT:
      case DT_PLTGOT: case DT_PLTRELSZ: case DT_JMPREL: case DT_PLTREL: case DT_SONAME:
        break;
      case DT_REL: case DT_RELSZ: case DT_RELENT:
        if (word != 4) return K_ENOSYS;
        break;
      case DT_RELA: case DT_RELASZ: case DT_RELAENT:
        if (word != 8) return K_ENOSYS;
        break;
      case DT_RELCOUNT: case DT_RELACOUNT:
        if (tag != (word == 4 ? DT_RELCOUNT : DT_RELACOUNT)) return K_ENOSYS;
        tag = RELCOUNT_SLOT;
        break;
      case DT_DEBUG:
        if (value || library) return K_EINVAL;
        break;
      case DT_BIND_NOW:
        if (value) return K_EINVAL;
        break;
      case DT_FLAGS:
        if (value & ~UINT64_C(8)) return K_ENOSYS;
        break;
      case DT_FLAGS_1:
        if (value & ~UINT64_C(1)) return K_ENOSYS;
        tag = FLAGS_1_SLOT;
        break;
      case DT_ELFDOS_SYSCALL_ABI:
        if (!library || fields->syscall_abi || (value != ELF_DOS_ABI && value != ELF_DOS_ABI_V2))
          return K_EINVAL;
        fields->syscall_abi = (uint8_t)value;
        continue;
      default:
        return K_ENOSYS;
    }
    uint32_t bit = UINT32_C(1) << tag;
    if (fields->present & bit) return K_EINVAL;
    fields->present |= bit;
    fields->values[tag] = value;
  }
  return K_EINVAL;
}

static const char *string_at(const struct native_object *object, uint64_t offset) {
  if (offset >= object->string_size) return 0;
  const char *start = (const char *)object->strings + offset;
  for (size_t i = (size_t)offset; i < object->string_size; ++i)
    if (!object->strings[i]) return start;
  return 0;
}

static bool soname(const char *name) {
  if (!name) return false;
  size_t n = 0;
  while (name[n] && name[n] != '.') {
    char c = name[n++];
    if (n > 8 || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '-' || c == '$' || c == '~')) return false;
  }
  return n && !strcmp(name + n, ".SO");
}

static int read_symbols(struct native_object *object, const uint64_t *tags, bool *has_undefined) {
  unsigned stride = object->encoding->symbol_size;
  if (tags[DT_SYMENT] != stride || !tags[DT_STRSZ] || tags[DT_STRSZ] > 4096) return K_EINVAL;
  object->strings = file_bytes(object, tags[DT_STRTAB], tags[DT_STRSZ], ELF_R, ELF_W);
  if (!object->strings || object->strings[0]) return K_EINVAL;
  object->string_size = (size_t)tags[DT_STRSZ];

  /* Use the existing SysV hash header for the bounded symbol count. A linear
   * lookup is sufficient for this profile and never follows untrusted chains. */
  const unsigned char *hash = file_bytes(object, tags[DT_HASH], 8, ELF_R, ELF_W);
  if (!hash) return K_EINVAL;
  uint32_t buckets = elf_u32(hash), chains = elf_u32(hash + 4);
  if (!buckets || buckets > MAX_SYMBOLS || !chains || chains > MAX_SYMBOLS ||
      !file_bytes(object, tags[DT_HASH], 8u + 4u * (buckets + chains), ELF_R, ELF_W))
    return K_EINVAL;
  for (uint32_t i = 0; i < buckets + chains; ++i)
    if (elf_u32(hash + 8 + i * 4) >= chains) return K_EINVAL;
  object->symbols = file_bytes(object, tags[DT_SYMTAB], chains * stride, ELF_R, ELF_W);
  if (!object->symbols) return K_EINVAL;
  object->symbol_count = chains;
#ifdef BSD_RUNTIME_SO
  object->strings_at = tags[DT_STRTAB];
  object->symbols_at = tags[DT_SYMTAB];
#endif
  static const unsigned char null_symbol[24];
  if (memcmp(object->symbols, null_symbol, stride)) return K_EINVAL;

  for (size_t i = 1; i < object->symbol_count; ++i) {
    const struct elf_symbol symbol = read_symbol(object, i);
    const char *name = string_at(object, symbol.name);
    const bool function = symbol.info == ELF_GLOBAL_FUNC;
    if (!name || !*name || symbol.other || (!function && symbol.info != ELF_GLOBAL_OBJECT)) return K_EINVAL;
    if (!symbol.section) {
      if (symbol.value || (function && symbol.size)) return K_EINVAL;
      *has_undefined = true;
      continue;
    }
    if (!object->name || symbol.section >= 0xff00 || !symbol.size) return K_EINVAL;
    if (function) {
      if (!file_bytes(object, symbol.value, symbol.size, ELF_X, ELF_W)) return K_EINVAL;
    } else if (!load_segment(object, symbol.value, symbol.size, ELF_R | ELF_W, ELF_X, false)) {
      return K_EINVAL;
    }
  }
  return K_OK;
}

struct elf_relocation {
  uint64_t slot;
  uint32_t type, index;
};

static struct elf_relocation read_relocation(const unsigned char *r, unsigned word) {
  uint32_t info = elf_u32(r + word);
  return (struct elf_relocation){
    elf_word(r, word), word == 4 ? info & 0xffu : info, word == 4 ? info >> 8 : elf_u32(r + 12)
  };
}

static int read_data_relocs(struct native_object *object, const struct dynamic_fields *fields,
                            const struct elf_program_header *dynamic, size_t *import_count) {
  const struct elf_encoding *encoding = object->encoding;
  const unsigned tag = encoding->relocation_tag;
  const unsigned word = encoding->word, stride = encoding->relocation_size;
  const uint32_t required = 7u << tag; /* DT_REL/RELA, byte count and entry size. */
  if (!(fields->present & (required | (1u << RELCOUNT_SLOT)))) return K_OK;
  const uint64_t *tags = fields->values;
  uint64_t bytes = tags[tag + 1];
  if ((fields->present & required) != required || tags[tag + 2] != stride || !bytes ||
      bytes > MAX_DATA_RELOCS * stride || (unsigned)bytes % stride) return K_EINVAL;
  unsigned count = (unsigned)bytes / stride;
  if (tags[RELCOUNT_SLOT] > count) return K_EINVAL;

  const unsigned char *relocs = file_bytes(object, tags[tag], bytes, ELF_R, ELF_W);
  if (!relocs) return K_EINVAL;
  const unsigned char *file = object->file.data;
  const unsigned char *hash = file_bytes(object, tags[DT_HASH], 8, ELF_R, ELF_W);
  uint64_t offset = (uint64_t)(relocs - file);
  if (overlaps(offset, bytes, (uint64_t)(hash - file), 8 + 4 * (elf_u32(hash) + object->symbol_count)) ||
      overlaps(offset, bytes, (uint64_t)(object->strings - file), object->string_size) ||
      overlaps(offset, bytes, (uint64_t)(object->symbols - file), object->symbol_count * encoding->symbol_size) ||
      (object->plt_relocs && overlaps(offset, bytes, (uint64_t)(object->plt_relocs - file), tags[DT_PLTRELSZ])))
    return K_EINVAL;

  for (unsigned i = 0; i < count; ++i) {
    const unsigned char *r = relocs + i * stride;
    struct elf_relocation reloc = read_relocation(r, word);
    if (reloc.type != ELF_RELATIVE && reloc.type != ELF_GLOB_DAT) return K_ENOSYS;
    const unsigned char *initial = file_bytes(object, reloc.slot, word, ELF_R | ELF_W, ELF_X);
    if ((reloc.slot & (word - 1)) || !initial ||
        overlaps(reloc.slot, word, dynamic->address, dynamic->file_size) ||
        (object->plt_count && overlaps(reloc.slot, word, object->got, (3 + object->plt_count) * word)))
      return K_EINVAL;
    for (unsigned j = 0; j < i; ++j)
      if (reloc.slot == elf_word(relocs + j * stride, word)) return K_EINVAL;

    /* REL takes the addend from the file-backed destination; RELA carries it. */
    uint64_t addend = word == 4 ? elf_u32(initial) : elf_u64(r + 16);
    if (reloc.type == ELF_RELATIVE) {
      if (reloc.index || (word == 8 && addend > INT64_MAX) ||
          !load_segment(object, addend, 1, ELF_R, 0, false)) return K_EINVAL;
    } else {
      if (addend || i < tags[RELCOUNT_SLOT] || *import_count == MAX_IMPORT_RELOCS) return K_EINVAL;
      ++*import_count;
    }
  }
  object->data_relocs = relocs;
  object->data_count = count;
  return K_OK;
}

static int read_object(struct native_object *object, const struct elf_headers *headers,
                       struct load_window *window, uint8_t syscall_abi) {
  const struct elf_program_header *dynamic = 0;
  struct dynamic_fields fields = {0};
  bool library = object->name != 0;
  const struct elf_encoding *encoding = object->encoding;
  const unsigned word = encoding->word;
  int error = plan_segments(object, headers, window, &dynamic);
  if (!error) error = read_dynamic(object->file.data + dynamic->offset, headers->dynamic_count,
                                   word, library, &fields);
  const uint32_t required = (1u << DT_HASH) | (1u << DT_STRTAB) | (1u << DT_STRSZ) |
                            (1u << DT_SYMTAB) | (1u << DT_SYMENT);
  if (error) return error;
  if ((fields.present & required) != required ||
      library != ((fields.present & (1u << DT_SONAME)) != 0)) return K_EINVAL;
  if (fields.syscall_abi && fields.syscall_abi != syscall_abi) return K_ENOSYS;

  const uint64_t *tags = fields.values;
  const uint32_t plt = (1u << DT_PLTGOT) | (1u << DT_PLTRELSZ) |
                       (1u << DT_PLTREL) | (1u << DT_JMPREL);
  if (fields.present & plt) {
    const unsigned stride = encoding->relocation_size;
    const uint64_t bytes = tags[DT_PLTRELSZ];
    if ((fields.present & plt) != plt || !fields.needed_count ||
        tags[DT_PLTREL] != encoding->relocation_tag || !bytes ||
        bytes > MAX_IMPORT_RELOCS * stride || (unsigned)bytes % stride)
      return K_EINVAL;
    object->plt_count = (unsigned)bytes / stride;
    object->plt_relocs = file_bytes(object, tags[DT_JMPREL], bytes, ELF_R, ELF_W);
    object->got = tags[DT_PLTGOT];
    if (!object->plt_relocs || (object->got & (word - 1)) ||
        !file_bytes(object, object->got, (3 + object->plt_count) * word,
                    ELF_R | ELF_W, ELF_X)) return K_EINVAL;
  }
  bool has_undefined = false;
  size_t import_count = object->plt_count;
  error = read_symbols(object, tags, &has_undefined);
  if (!error) error = read_data_relocs(object, &fields, dynamic, &import_count);
  if (error) return error;
  if (import_count && !fields.needed_count) return K_EINVAL;
  if (!import_count && (!library || has_undefined)) return K_EINVAL;
  if (library) {
    const char *name = string_at(object, tags[DT_SONAME]);
    if (!name || strcmp(name, object->name)) return K_EINVAL;
  }
  for (size_t i = 0; i < fields.needed_count; ++i) {
    const char *name = string_at(object, fields.needed[i]);
    if (!soname(name)) return K_EINVAL;
    for (size_t j = 0; j < i; ++j)
      if (!strcmp(name, object->needed[j])) return K_EINVAL;
    object->needed[i] = name;
  }
  object->dependency_count = fields.needed_count;
  return K_OK;
}

static int lookup(const struct native_object *object, const char *name, uint8_t type,
                  uint64_t size, uint64_t *target, size_t *actual_size) {
  for (size_t i = 1; i < object->symbol_count; ++i) {
    const struct elf_symbol symbol = read_symbol(object, i);
    if (!symbol.section || strcmp(name, string_at(object, symbol.name))) continue;
    if (symbol.info != type || (size && symbol.size != size)) return K_EINVAL;
    *target = object->bias + symbol.value;
    if (actual_size) *actual_size = (size_t)symbol.size;
    return K_OK;
  }
  return K_ENOENT;
}

#ifdef BSD_RUNTIME_SO
#ifdef BSD_SO_NATIVE32
static const struct elf_encoding *const runtime_encoding = &elf32;
#else
static const struct elf_encoding *const runtime_encoding = &elf64;
#endif

bool bsd_so_name_valid(const char *name) {
  return soname(name);
}

int bsd_so_find(const struct SO_API(so) *module, const char *name, enum SO_API(so_kind) kind,
                uintptr_t *address, size_t *bytes) {
  const struct native_object object = {
    .encoding = runtime_encoding, .bias = module->base, .strings = module->strings, .symbols = module->symbols,
    .string_size = module->string_bytes, .symbol_count = module->symbol_count
  };
  uint64_t target;
  uint8_t type = kind == SO_KIND(FUNCTION) ? ELF_GLOBAL_FUNC : ELF_GLOBAL_OBJECT;
  int error = lookup(&object, name, type, 0, &target, bytes);
  if (!error) *address = (uintptr_t)target;
  return error;
}
#endif

static int stage_library(struct native_graph *graph, const char *name) {
  if (graph->object_count == K_ELF_MAX_LIBRARIES + graph->first_library ||
      !graph->staging_left) return K_ERANGE;
  struct native_object *object = &graph->objects[graph->object_count];
  size_t limit = graph->staging_left < K_ELF_FILE_LIMIT ? graph->staging_left : K_ELF_FILE_LIMIT;
  int error = graph->source->read(graph->source->context, name, limit, &object->file);
  if (error) return error;
  ++graph->object_count;
  object->name = name;
  object->encoding = graph->objects[0].encoding;
  if (object->file.size > K_ELF_FILE_LIMIT) return K_EINVAL;
  if (object->file.size > limit) return K_ERANGE;
  graph->staging_left -= (object->file.size + K_PAGE_SIZE - 1) & ~(size_t)(K_PAGE_SIZE - 1);
  struct elf_headers headers;
  if (!inspect_object(&object->file, object->encoding, false, false, &headers) || headers.kind != ET_DYN ||
      headers.entry || !headers.dynamic_count) return K_EINVAL;
  return read_object(object, &headers, &graph->window, graph->syscall_abi);
}

static int load_dependencies(struct native_graph *graph, struct native_object *object, size_t depth) {
  object->active = true;
  for (size_t i = 0; i < object->dependency_count; ++i) {
    const char *name = object->needed[i];
    size_t index = graph->first_library;
    while (index < graph->object_count && strcmp(graph->objects[index].name, name)) ++index;
    int error = K_OK;
    if (index < graph->object_count && graph->objects[index].active) error = K_ELOOP;
    else if (depth == K_ELF_MAX_DEPTH) error = K_ERANGE;
    else if (index == graph->object_count) {
      error = stage_library(graph, name);
      if (!error) error = load_dependencies(graph, &graph->objects[index], depth + 1);
    }
    /* A previously completed dependency can arrive by a longer path. */
    size_t height = 0;
    if (!error) {
      height = graph->objects[index].dependency_height + 1;
      if (height > K_ELF_MAX_DEPTH - depth) error = K_ERANGE;
    }
    if (error) {
      if (!graph->diagnostic->libraries[0][0]) strcpy(graph->diagnostic->libraries[0], name);
      return error;
    }
    object->dependencies[i] = index;
    if (object->dependency_height < height) object->dependency_height = height;
  }
  object->active = false;
  return K_OK;
}

static int bind_import(struct native_graph *graph, const struct native_object *object,
                       struct elf_relocation reloc, uint64_t *target) {
  if (!reloc.index || reloc.index >= object->symbol_count) return K_EINVAL;
  const struct elf_symbol symbol = read_symbol(object, reloc.index);
  if (symbol.section || (reloc.type == ELF_JUMP_SLOT && symbol.info != ELF_GLOBAL_FUNC)) return K_EINVAL;
  const char *name = string_at(object, symbol.name);
  int result = K_ENOENT;
  for (size_t j = 0; j < object->dependency_count; ++j) {
    result = lookup(&graph->objects[object->dependencies[j]], name, symbol.info, symbol.size, target, 0);
    if (result == K_OK) return K_OK;
    if (result != K_ENOENT) break;
  }
  if (object->name) strcpy(graph->diagnostic->importer, object->name);
  for (size_t j = 0; j < object->dependency_count; ++j)
    strcpy(graph->diagnostic->libraries[j], object->needed[j]);
  return result;
}

static int bind_imports(struct native_graph *graph, struct native_object *object) {
  const unsigned word = object->encoding->word;
  const unsigned stride = object->encoding->relocation_size;
  const uint64_t first = object->got + 3 * word;
  uint64_t seen = 0;
  for (size_t i = 0; i < object->plt_count; ++i) {
    const unsigned char *r = object->plt_relocs + i * stride;
    struct elf_relocation reloc = read_relocation(r, word);
    if (reloc.type != ELF_JUMP_SLOT || (word == 8 && elf_u64(r + 16))) return K_ENOSYS;
    if ((reloc.slot & (word - 1)) ||
        !fits(reloc.slot, word, first, object->plt_count * word)) return K_EINVAL;
    /* The bounded range check limits this delta to the size of the small GOT. */
    uint64_t bit = UINT64_C(1) << ((unsigned)(reloc.slot - first) / word);
    if (seen & bit) return K_EINVAL;
    seen |= bit;

    int error = bind_import(graph, object, reloc, &object->targets[i]);
    if (error) return error;
  }
  size_t target = object->plt_count;
  for (size_t i = 0; i < object->data_count; ++i) {
    struct elf_relocation reloc = read_relocation(object->data_relocs + i * stride, word);
    if (reloc.type != ELF_GLOB_DAT) continue;
    int error = bind_import(graph, object, reloc, &object->targets[target++]);
    if (error) return error;
  }
  return K_OK;
}

static int bind_graph(struct native_graph *graph) {
  for (size_t i = 0; i < graph->object_count; ++i) {
    struct native_object *object = &graph->objects[i];
    int error = bind_imports(graph, object);
    if (!error) continue;
    if (object->name && !graph->diagnostic->libraries[0][0])
      strcpy(graph->diagnostic->libraries[0], object->name);
    return error;
  }
  return K_OK;
}

#ifdef BSD_RUNTIME_SO
struct relocation_destination { uintptr_t base; };

static unsigned char *patch_address(const struct relocation_destination *dest, uint64_t slot, unsigned word) {
  /* All slots were validated as aligned and contained in a writable segment
   * before the SDK committed those pages. */
  (void)word;
  return (unsigned char *)(uintptr_t)(dest->base + slot);
}
#else
struct relocation_destination {
  const struct k_hal *hal;
  const struct k_image *image;
  uintptr_t base;
};

static unsigned char *patch_address(const struct relocation_destination *dest, uint64_t slot, unsigned word) {
  const struct k_image *image = dest->image;
  for (size_t j = 0; j < image->page_count; ++j) {
    const struct k_image_page *page = &image->pages[j];
    if (!(page->flags & K_VM_WRITE) || !fits(slot, word, page->virtual_address, K_PAGE_SIZE)) continue;
    unsigned char *data = dest->hal->phys_to_virt(page->physical_address);
    return data ? data + (slot - page->virtual_address) : NULL;
  }
  return NULL;
}
#endif

static int patch_pointer(const struct relocation_destination *dest, uint64_t slot,
                         uint64_t value, unsigned word) {
  unsigned char *data = patch_address(dest, slot, word);
  if (!data) return K_EFAULT;
  value += dest->base;
  for (unsigned n = 0; n < word; ++n) data[n] = (unsigned char)(value >> (n * 8));
  return K_OK;
}

static int patch_relocations(const struct relocation_destination *dest,
                             const struct native_object *object) {
  const unsigned word = object->encoding->word, stride = object->encoding->relocation_size;
  for (size_t i = 0; i < object->plt_count; ++i) {
    uint64_t slot = object->bias + elf_word(object->plt_relocs + i * stride, word);
    int error = patch_pointer(dest, slot, object->targets[i], word);
    if (error) return error;
  }
  size_t target = object->plt_count;
  for (size_t i = 0; i < object->data_count; ++i) {
    const unsigned char *r = object->data_relocs + i * stride;
    struct elf_relocation reloc = read_relocation(r, word);
    uint64_t value;
    if (reloc.type == ELF_GLOB_DAT) {
      value = object->targets[target++];
    } else {
      const unsigned char *initial = file_bytes(object, reloc.slot, word, ELF_R | ELF_W, ELF_X);
      if (!initial) return K_EFAULT;
      value = object->bias + (word == 4 ? elf_u32(initial) : elf_u64(r + 16));
    }
    int error = patch_pointer(dest, object->bias + reloc.slot, value, word);
    if (error) return error;
  }
  return K_OK;
}

#ifndef BSD_RUNTIME_SO
int k_image_load_from_disk(struct k_image *image, struct k_pmm *pmm, const struct k_hal *hal,
                           const struct k_elf_file *app, struct k_services *services,
                           const struct k_elf_source *source, struct k_elf_link_error *diagnostic) {
  if (!image || image->page_count || !pmm || !hal || !app || !services || !diagnostic ||
      !hal->phys_to_virt || !hal->map_page || !hal->unmap_page) return K_EINVAL;
  memset(diagnostic, 0, sizeof(*diagnostic));
  services->span_count = 0;
  const bool i386 = hal->elf_machine == EM_386;
  const struct elf_encoding *encoding = i386 ? &elf32 : NULL;
#ifndef K32_DISK
  if (hal->elf_machine == EM_X86_64) encoding = &elf64;
#endif
  if (!encoding)
    return k_image_load(image, pmm, hal, app->data, app->size, services);
  if (app->size > K_ELF_FILE_LIMIT) return K_EINVAL;

  struct elf_headers headers;
  if (!inspect_object(app, encoding, true, hal->native32_v2, &headers)) return K_EINVAL;
  if (i386 && headers.kind == ET_DYN) return K_ENOSYS;
  if (headers.kind != ET_EXEC) return K_EINVAL;
  if (!headers.dynamic_count)
    return k_image_load_static(image, pmm, hal, app->data, app->size, services,
                               (uint8_t)headers.syscall_abi);
  if (!source || !source->read || !source->release ||
      hal->vm_size < 16 * K_PAGE_SIZE || hal->vm_base > UINT64_MAX - hal->vm_size ||
      hal->vm_base % K_PAGE_SIZE || hal->vm_size % K_PAGE_SIZE) return K_EINVAL;

  uint64_t top = hal->vm_base + hal->vm_size;
  if (i386 && top > UINT32_MAX) return K_EINVAL;
  int error;
#ifdef K32_DISK
  const size_t work_pages = (sizeof(struct native_graph) + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
  uint64_t work;
  error = k_pages_alloc(pmm, work_pages, &work);
  if (error) return error;
  struct native_graph *graph = hal->phys_to_virt(work);
  if (!graph) {
    int cleanup = k_pages_free(pmm, work, work_pages);
    return cleanup ? cleanup : K_EFAULT;
  }
#else
  struct native_graph workspace;
  struct native_graph *graph = &workspace;
#endif
  memset(graph, 0, sizeof(*graph));
  graph->objects[0].file = *app;
  graph->objects[0].encoding = encoding;
  graph->object_count = graph->first_library = 1;
  graph->syscall_abi = (uint8_t)headers.syscall_abi;
  graph->staging_left = K_ELF_STAGING_LIMIT - ((app->size + K_PAGE_SIZE - 1) & ~(size_t)(K_PAGE_SIZE - 1));
  graph->window = (struct load_window){
    .start = hal->vm_base, .end = top - (i386 ? 5 : 4) * K_PAGE_SIZE,
    .next = hal->vm_base, .pages_left = K_ELF_LOAD_PAGES,
    .spans_left = sizeof(services->spans) / sizeof(services->spans[0]) - 1
  };
  graph->source = source;
  graph->diagnostic = diagnostic;
  error = read_object(&graph->objects[0], &headers, &graph->window, graph->syscall_abi);
  if (!error) error = load_dependencies(graph, &graph->objects[0], 0);
  if (!error) error = bind_graph(graph);
  for (size_t i = 0; i < graph->object_count && !error; ++i) {
    const struct native_object *object = &graph->objects[i];
    error = k_image_map_segments(image, pmm, hal, object->file.data, services,
                                 object->segments, object->segment_count);
    if (error && object->name) strcpy(diagnostic->libraries[0], object->name);
  }
  const struct relocation_destination dest = {.hal = hal, .image = image};
  for (size_t i = 0; i < graph->object_count && !error; ++i) {
    const struct native_object *object = &graph->objects[i];
    error = patch_relocations(&dest, object);
    if (error && object->name) strcpy(diagnostic->libraries[0], object->name);
  }
  if (!error) error = k_image_map_stack(image, pmm, hal, services, headers.entry, top);
  while (graph->object_count > 1) source->release(source->context, &graph->objects[--graph->object_count].file);
#ifdef K32_DISK
  int cleanup = k_pages_free(pmm, work, work_pages);
  if (cleanup) error = cleanup;
#endif
  if (!error) image->syscall_abi = (uint8_t)headers.syscall_abi;
  return error ? k_image_abort(image, pmm, hal, services, error) : K_OK;
}
#else
#define SO_ERR(name) (-(int32_t)SO_V2(ERROR_##name))
#define SO_RW (SO_V2(MEM_PROT_READ) | SO_V2(MEM_PROT_WRITE))
_Static_assert(K_ELF_MAX_LIBRARIES <= SO_V2(MAX_MEM_BLOCKS), "one staging block per library");

static int map_graph(const struct native_graph *graph, SO_RECORD(vm_reserve_reply) *region) {
  int error = SO_SYSCALL(vm_reserve)(0, graph->window.next, 0, region);
  if (error) return error;
  const struct relocation_destination dest = {.base = (uintptr_t)region->address};
  for (size_t i = 0; i < graph->object_count; ++i) {
    const struct native_object *object = &graph->objects[i];
    for (size_t j = 0; j < object->segment_count; ++j) {
      const struct image_segment *segment = &object->segments[j];
      error = SO_SYSCALL(vm_commit)(region->region, segment->address, segment->rounded, SO_RW);
      if (error) return error;
      memcpy((void *)(uintptr_t)(dest.base + segment->address), object->file.data + segment->offset,
             (size_t)segment->filesz);
    }
  }
  for (size_t i = 0; i < graph->object_count; ++i) {
    if (patch_relocations(&dest, &graph->objects[i])) return SO_ERR(BAD_FORMAT);
  }
  for (size_t i = 0; i < graph->object_count; ++i) {
    const struct native_object *object = &graph->objects[i];
    for (size_t j = 0; j < object->segment_count; ++j) {
      const struct image_segment *segment = &object->segments[j];
      if (segment->flags & ELF_X) {
        error = SO_SYSCALL(jit_publish)(region->region, segment->address, segment->rounded);
      } else if (!(segment->flags & ELF_W)) {
        error = SO_SYSCALL(vm_protect)(region->region, segment->address, segment->rounded,
                                   SO_V2(MEM_PROT_READ));
      }
      if (error) return error;
    }
  }
  return 0;
}

static int load_group(struct native_graph *graph, const char *name, const struct k_elf_source *source,
                      SO_RECORD(vm_reserve_reply) *region, struct SO_API(so) *module) {
  struct k_elf_link_error diagnostic = {0};
  struct native_object *root = &graph->objects[0];
  root->encoding = runtime_encoding;
  graph->syscall_abi = ELF_DOS_ABI_V2;
  graph->staging_left = SO_V2(MAX_MEM_BYTES);
  graph->window = (struct load_window){
    .end = SO_V2(MAX_MEM_BYTES), .pages_left = SO_V2(MAX_MEM_BYTES) / K_PAGE_SIZE,
    .spans_left = SO_V2(MAX_MEM_BYTES) / K_PAGE_SIZE
  };
  graph->source = source;
  graph->diagnostic = &diagnostic;
  int format = stage_library(graph, name);
  if (!format) format = load_dependencies(graph, root, 0);
  if (!format) format = bind_graph(graph);
  int error;
  switch (format) {
    case K_OK: error = map_graph(graph, region); break;
    case K_ENOSYS: error = SO_ERR(NOT_SUPPORTED); break;
    case K_ENOENT: error = SO_ERR(NOENT); break;
    case K_ENOMEM: case K_ERANGE: error = SO_ERR(LIMIT); break;
    default: error = SO_ERR(BAD_FORMAT); break;
  }
  if (!error) {
    const uintptr_t base = (uintptr_t)(region->address + root->bias);
    *module = (struct SO_API(so)){
      .region = region->region, .base = base,
      .strings = (const unsigned char *)(base + (uintptr_t)root->strings_at),
      .symbols = (const unsigned char *)(base + (uintptr_t)root->symbols_at), .string_bytes = root->string_size,
      .symbol_count = root->symbol_count
    };
  }
  while (graph->object_count) source->release(source->context, &graph->objects[--graph->object_count].file);
  return error;
}

int bsd_so_load(const char *name, const struct k_elf_source *source, struct SO_API(so) *module) {
  SO_RECORD(vm_reserve_reply) work, region = {0};
  int error = SO_SYSCALL(vm_reserve)(0, sizeof(struct native_graph), 0, &work);
  if (error) return error;
  error = SO_SYSCALL(vm_commit)(work.region, 0, work.actual_size, SO_RW);
  struct SO_API(so) loaded;
  if (!error) {
    /* VM commit allocates zeroed pages. The graph can exceed the user stack. */
    error = load_group((struct native_graph *)(uintptr_t)work.address, name, source, &region, &loaded);
  }
  int cleanup = SO_SYSCALL(vm_release)(work.region);
  if (cleanup) error = cleanup;
  if (error) {
    if (region.region) {
      cleanup = SO_SYSCALL(vm_release)(region.region);
      if (cleanup) return cleanup;
    }
    return error;
  }
  *module = loaded;
  return 0;
}
#endif
