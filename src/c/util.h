/*
 * Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)
 * SPDX-License-Identifier: MIT
 *
 * Shared C11/POSIX helper declarations keeping low-level memory management,
 * locale/iconv conversions, bounded integer parsing, table lookups, debugging
 * introspection, and diagnostic formatting out of bytedump-c.c.
 */

#ifndef BYTEDUMP_UTIL_H
#define BYTEDUMP_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#define ATTRIBUTE_TABLE_SIZE 256

#if defined(__GNUC__)
#define PRINTF_FORMAT(fmt_idx, arg_idx) __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define PRINTF_FORMAT(fmt_idx, arg_idx)
#endif

typedef struct {
    const char *key;
    char **entries;
} AttributeTableSlot;

typedef struct {
    AttributeTableSlot *slots;
    size_t count;
} AttributeTables;

typedef struct {
    const char *name;
    int id;
} KeywordEntry;

typedef enum {
    SETTING_BOOL,
    SETTING_INT,
    SETTING_INT64,
    SETTING_STRING
} SettingType;

typedef struct {
    const char *name;
    SettingType type;
    const void *address;
} SettingEntry;

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} StringBuffer;

typedef struct {
    const char *key;
    const char *value;
} StringEntry;

///////////////////////////////////
//
// Attribute Table Helpers
//
///////////////////////////////////

void
attribute_tables_dump(const AttributeTables *tables, const char *key, const char *prefix);

char **
attribute_tables_find(const AttributeTables *tables, const char *key);

char **
attribute_tables_get(AttributeTables *tables, const char *key);

void
attribute_tables_init(AttributeTables *tables, const char *const *keys, size_t count);

void
attribute_tables_set(char **table, int index, const char *attribute);

///////////////////////////////////
//
// Debug Settings Helpers
//
///////////////////////////////////

void
dump_debug_settings(const SettingEntry *entries, size_t entry_count, const char *prefixes);

///////////////////////////////////
//
// Error Functions
//
///////////////////////////////////

const char *
get_program_name(void);

_Noreturn void
internal_error_at(const char *file, int line, const char *fmt, ...) PRINTF_FORMAT(3, 4);

#define internal_error(...) internal_error_at(__FILE__, __LINE__, __VA_ARGS__)

_Noreturn void
range_error(const char *fmt, ...) PRINTF_FORMAT(1, 2);

void
set_program_name(const char *name);

_Noreturn void
user_error(const char *fmt, ...) PRINTF_FORMAT(1, 2);

///////////////////////////////////
//
// Locale and Path Helpers
//
///////////////////////////////////

bool
decode_locale_codepoints(
    const char *str,
    size_t byte_length,
    uint32_t **codepoints_out,
    size_t *count_out
);

char *
encode_codepoint_to_locale(uint32_t codepoint);

void
init_user_locale(void);

bool
is_user_printable(const char *str);

int
locale_char_length(const char *str);

const char *
path_basename(const char *path);

bool
path_is_directory(const char *path);

bool
path_is_readable(const char *path);

///////////////////////////////////
//
// Memory and String Helpers
//
///////////////////////////////////

const char *
delimit(const char *str);

const char *
delimit_args(int count, char *const *args);

const char *
delimit_int(int64_t value);

int
lookup_keyword(const char *target, const KeywordEntry *table, size_t count, int default_id);

const char *
lookup_string(const char *key, const StringEntry *table, size_t count);

void
sb_append(StringBuffer *sb, const char *str);

void
sb_append_n(StringBuffer *sb, const char *data, size_t length);

void
sb_free(StringBuffer *sb);

void
sb_init(StringBuffer *sb);

char *
spaces_string(int count);

char *
string_to_literal(const char *source, bool quote);

char *
trim_whitespace(const char *str);

char *
xasprintf(const char *fmt, ...) PRINTF_FORMAT(1, 2);

void *
xcalloc(size_t count, size_t size);

void *
xmalloc(size_t size);

void *
xrealloc(void *ptr, size_t size);

char *
xstrdup(const char *str);

char *
xstrndup(const char *str, size_t length);

///////////////////////////////////
//
// Numeric Parsing Helpers
//
///////////////////////////////////

int
parse_bounded_int(const char *literal, int min, int max, int fail);

int64_t
parse_bounded_int64(const char *literal, int64_t min, int64_t max, int64_t fail);

int
parse_decimal_int(const char *literal);

int
parse_selector_int(const char *digits, int radix);

int
parse_unsigned_int(const char *literal);

int64_t
parse_unsigned_int64(const char *literal);

#endif

