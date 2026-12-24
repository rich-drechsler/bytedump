/*
 * Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)
 * SPDX-License-Identifier: MIT
 *
 * Support routines for the C implementation of bytedump, covering attribute
 * tables, --debug=settings formatting, error reporting, POSIX locale/iconv
 * encoding checks, memory/string utilities, and bounded integer parsing.
 *
 * Source Guide:
 *
 *   Module State             - Program name, active codeset, iconv descriptors,
 *                              and rotating ring slots for delimit*().
 *   Attribute Table Helpers  - Lazy 256-entry color attribute tables and debug
 *                              dumping (mirroring AttributeTables.java).
 *   Debug Settings Helpers   - Prefix-grouped, sorted introspection output for
 *                              --debug=settings.
 *   Error Functions          - One-line stderr diagnostics matching Terminator
 *                              output conventions across repository versions.
 *   Locale and Path Helpers  - LC_CTYPE initialization, printability/width
 *                              checks, UTF-32/locale iconv conversions, and
 *                              filesystem queries.
 *   Memory and String Helpers- Checked allocations, dynamic StringBuffer,
 *                              delimit*(), string escaping, and table lookups.
 *   Numeric Parsing Helpers  - Bounded C-style, decimal, and selector integer
 *                              conversions (mirroring StringTo.java).
 *   Private Helpers          - Internal qsort comparator, digit validation,
 *                              and delimit ring-buffer management.
 */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <iconv.h>
#include <inttypes.h>
#include <langinfo.h>
#include <limits.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

#include "util.h"

///////////////////////////////////
//
// Module State
//
///////////////////////////////////

#define DELIMIT_RING_SIZE 8

static char *delimit_ring[DELIMIT_RING_SIZE] = {
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};
static size_t delimit_ring_index = 0;

static const char *program_name = "bytedump-c";
static char *user_codeset = NULL;
static iconv_t cd_from_utf32 = (iconv_t)-1;
static iconv_t cd_to_utf32 = (iconv_t)-1;

static int
compare_setting_entries(const void *left, const void *right);

static bool
has_valid_digits(const char *digits, int radix);

static const char *
store_delimit_slot(char *allocated);

///////////////////////////////////
//
// Attribute Table Helpers
//
///////////////////////////////////

void
attribute_tables_dump(const AttributeTables *tables, const char *key, const char *prefix) {

    char **table;
    const char *safe_prefix;
    const char *value;
    char index_tag[16];
    int count;
    int index;

    //
    // Reproduces the debugging output from AttributeTables.java and the
    // original Bash implementation when --debug=background or
    // --debug=foreground is requested. Only non-NULL byte slots are counted
    // and emitted.
    //

    table = attribute_tables_find(tables, key);
    if (table != NULL) {
        count = 0;
        for (index = 0; index < ATTRIBUTE_TABLE_SIZE; index++) {
            if (table[index] != NULL) {
                count++;
            }
        }
        if (count > 0) {
            safe_prefix = (prefix != NULL) ? prefix : "";
            fprintf(stderr, "%s%s[%d]:\n", safe_prefix, key, count);
            for (index = 0; index < ATTRIBUTE_TABLE_SIZE; index++) {
                value = table[index];
                if (value != NULL) {
                    snprintf(index_tag, sizeof(index_tag), "[%d]", index);
                    fprintf(stderr, "%s  %5s=\"%s\"\n", safe_prefix, index_tag, value);
                }
            }
            fprintf(stderr, "\n");
        }
    }
}


char **
attribute_tables_find(const AttributeTables *tables, const char *key) {

    char **result;
    size_t index;

    //
    // Returns the 256-entry table for key if it has already been allocated,
    // or NULL if no command line option ever touched key.
    //

    result = NULL;
    if (tables != NULL && key != NULL) {
        for (index = 0; index < tables->count; index++) {
            if (strcmp(tables->slots[index].key, key) == 0) {
                result = tables->slots[index].entries;
                break;
            }
        }
    }

    return(result);
}


char **
attribute_tables_get(AttributeTables *tables, const char *key) {

    AttributeTableSlot *slot;
    char **result;
    size_t index;

    //
    // Returns the 256-entry table associated with key, lazily allocating it on
    // the first request so runs without color options skip allocating attribute
    // arrays. Requesting an unregistered key is a programming mistake.
    //

    slot = NULL;
    result = NULL;
    if (tables != NULL && key != NULL) {
        for (index = 0; index < tables->count; index++) {
            if (strcmp(tables->slots[index].key, key) == 0) {
                slot = &tables->slots[index];
                break;
            }
        }
    }

    if (slot != NULL) {
        if (slot->entries == NULL) {
            slot->entries = xcalloc(ATTRIBUTE_TABLE_SIZE, sizeof(*slot->entries));
        }
        result = slot->entries;
    } else {
        internal_error("%s is not a registered attribute table key", delimit(key));
    }

    return(result);
}


void
attribute_tables_init(AttributeTables *tables, const char *const *keys, size_t count) {

    size_t index;

    //
    // Registers the allowed attribute table names in their declaration order
    // while leaving every table NULL until requested by attribute_tables_get().
    // Preserving registration order guarantees BACKGROUND escapes are applied
    // before FOREGROUND escapes in initialize5_attributes().
    //

    if (tables != NULL && keys != NULL && count > 0) {
        tables->slots = xcalloc(count, sizeof(*tables->slots));
        tables->count = count;
        for (index = 0; index < count; index++) {
            if (keys[index] != NULL) {
                tables->slots[index].key = keys[index];
                tables->slots[index].entries = NULL;
            } else {
                internal_error("null attribute table keys are not allowed");
            }
        }
    } else {
        internal_error("attribute_tables_init requires at least one key");
    }
}


void
attribute_tables_set(char **table, int index, const char *attribute) {

    //
    // Replaces the attribute name stored at byte slot index, freeing any
    // previously assigned string so repeated color options overwrite cleanly.
    //

    if (table != NULL && index >= 0 && index < ATTRIBUTE_TABLE_SIZE) {
        free(table[index]);
        table[index] = (attribute != NULL) ? xstrdup(attribute) : NULL;
    }
}

///////////////////////////////////
//
// Debug Settings Helpers
//
///////////////////////////////////

void
dump_debug_settings(const SettingEntry *entries, size_t entry_count, const char *prefixes) {

    StringBuffer buffer;
    const SettingEntry **matched;
    const SettingEntry *entry;
    bool *consumed;
    const char *cursor;
    const char *prefix_start;
    const char *str_value;
    char *formatted;
    char *literal;
    char *prefix;
    size_t index;
    size_t matched_count;
    size_t prefix_len;
    size_t total_consumed;

    //
    // Groups registered setting variables by the space-separated prefixes in
    // prefixes (e.g., "DUMP ADDR BYTE TEXT DEBUG PROGRAM"), sorts each group
    // lexicographically by variable name, and prints the formatted values to
    // standard error in the exact layout produced by ByteDump.java.
    //

    if (entries != NULL && entry_count > 0 && prefixes != NULL) {
        sb_init(&buffer);
        consumed = xcalloc(entry_count, sizeof(*consumed));
        matched = xcalloc(entry_count, sizeof(*matched));
        total_consumed = 0;
        cursor = prefixes;

        while (*cursor != '\0') {
            while (*cursor == ' ' || *cursor == '\t') {
                cursor++;
            }
            if (*cursor == '\0') {
                break;
            }

            prefix_start = cursor;
            while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') {
                cursor++;
            }
            prefix_len = (size_t)(cursor - prefix_start);
            prefix = xstrndup(prefix_start, prefix_len);

            matched_count = 0;
            for (index = 0; index < entry_count; index++) {
                if (!consumed[index] && strncmp(entries[index].name, prefix, prefix_len) == 0) {
                    matched[matched_count++] = &entries[index];
                    consumed[index] = true;
                    total_consumed++;
                }
            }
            free(prefix);

            if (matched_count > 0) {
                qsort(matched, matched_count, sizeof(*matched), compare_setting_entries);
                for (index = 0; index < matched_count; index++) {
                    entry = matched[index];
                    formatted = NULL;
                    if (entry->type == SETTING_BOOL) {
                        formatted = xasprintf(
                            "[Debug]    %s=%s\n",
                            entry->name,
                            (*(const bool *)entry->address) ? "true" : "false"
                        );
                    } else if (entry->type == SETTING_INT) {
                        formatted = xasprintf(
                            "[Debug]    %s=%d\n",
                            entry->name,
                            *(const int *)entry->address
                        );
                    } else if (entry->type == SETTING_INT64) {
                        formatted = xasprintf(
                            "[Debug]    %s=%" PRId64 "\n",
                            entry->name,
                            *(const int64_t *)entry->address
                        );
                    } else if (entry->type == SETTING_STRING) {
                        str_value = *(const char *const *)entry->address;
                        if (str_value == NULL) {
                            formatted = xasprintf("[Debug]    %s=null\n", entry->name);
                        } else {
                            literal = string_to_literal(str_value, true);
                            formatted = xasprintf("[Debug]    %s=%s\n", entry->name, literal);
                            free(literal);
                        }
                    }
                    if (formatted != NULL) {
                        sb_append(&buffer, formatted);
                        free(formatted);
                    }
                }
                sb_append(&buffer, "[Debug]\n");
            }
        }

        fprintf(stderr, "[Debug] Settings[%zu]:\n%s\n", total_consumed, (buffer.data != NULL) ? buffer.data : "");
        free(matched);
        free(consumed);
        sb_free(&buffer);
    }
}

///////////////////////////////////
//
// Error Functions
//
///////////////////////////////////

const char *
get_program_name(void) {

    //
    // Returns the program basename registered at startup.
    //

    return(program_name);
}


_Noreturn void
internal_error_at(const char *file, int line, const char *fmt, ...) {

    va_list args;
    const char *base_file;

    //
    // Prints a one-line internal error diagnostic including source file and
    // line number (matching Java's Terminator -tag=InternalError
    // -info=location output) and exits with status 1.
    //

    base_file = (file != NULL) ? path_basename(file) : "File unknown";
    fprintf(stderr, "%s: ", program_name);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, " [InternalError] [%s; Line %d]\n", base_file, line);
    exit(EXIT_FAILURE);
}


_Noreturn void
range_error(const char *fmt, ...) {

    va_list args;

    //
    // Prints a one-line numeric range diagnostic (matching Java's Terminator
    // -tag=RangeError output) and exits with status 1.
    //

    fprintf(stderr, "%s: ", program_name);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, " [RangeError]\n");
    exit(EXIT_FAILURE);
}


void
set_program_name(const char *name) {

    //
    // Records the program basename used as the prefix in diagnostic messages.
    //

    if (name != NULL && name[0] != '\0') {
        program_name = name;
    }
}


_Noreturn void
user_error(const char *fmt, ...) {

    va_list args;

    //
    // Prints a one-line user or file I/O diagnostic (matching Java's
    // Terminator -tag=Error output) and exits with status 1.
    //

    fprintf(stderr, "%s: ", program_name);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, " [Error]\n");
    exit(EXIT_FAILURE);
}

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
) {

    uint32_t *codepoints;
    unsigned char *out_bytes;
    char *in_copy;
    char *in_ptr;
    char *out_ptr;
    size_t converted;
    size_t count;
    size_t in_left;
    size_t index;
    size_t out_capacity;
    size_t out_left;
    bool decoded;
    bool ok;

    //
    // Decodes a byte slice in the user's locale encoding into an array of
    // Unicode code points for Rust-style raw string selectors (r"...").
    //
    // Using UTF-32BE via iconv ensures multibyte UTF-8 characters (such as
    // U+00F7 encoded as 0xC3 0xB7, or U+20AC encoded as 0xE2 0x82 0xAC) and
    // single-byte non-Latin-1 characters (such as 0xA4 -> U+20AC in
    // ISO-8859-15) yield their true Unicode code points rather than raw bytes.
    // If str contains bytes that are not valid in the active locale, we fall
    // back to 1-to-1 unsigned byte values.
    //

    ok = false;
    if (codepoints_out != NULL && count_out != NULL) {
        *codepoints_out = NULL;
        *count_out = 0;

        if (str != NULL) {
            if (byte_length == 0) {
                ok = true;
            } else {
                decoded = false;
                if (cd_to_utf32 != (iconv_t)-1) {
                    iconv(cd_to_utf32, NULL, NULL, NULL, NULL);
                    in_copy = xmalloc(byte_length);
                    memcpy(in_copy, str, byte_length);
                    out_capacity = byte_length * 4;
                    out_bytes = xmalloc(out_capacity);

                    in_ptr = in_copy;
                    in_left = byte_length;
                    out_ptr = (char *)out_bytes;
                    out_left = out_capacity;

                    converted = iconv(cd_to_utf32, &in_ptr, &in_left, &out_ptr, &out_left);
                    if (converted == 0 && in_left == 0) {
                        count = (out_capacity - out_left) / 4;
                        codepoints = xcalloc((count > 0) ? count : 1, sizeof(*codepoints));
                        for (index = 0; index < count; index++) {
                            codepoints[index] =
                                ((uint32_t)out_bytes[4 * index] << 24) |
                                ((uint32_t)out_bytes[4 * index + 1] << 16) |
                                ((uint32_t)out_bytes[4 * index + 2] << 8) |
                                (uint32_t)out_bytes[4 * index + 3];
                        }
                        *codepoints_out = codepoints;
                        *count_out = count;
                        decoded = true;
                    }

                    free(out_bytes);
                    free(in_copy);
                }

                if (!decoded) {
                    codepoints = xcalloc(byte_length, sizeof(*codepoints));
                    for (index = 0; index < byte_length; index++) {
                        codepoints[index] = (unsigned char)str[index];
                    }
                    *codepoints_out = codepoints;
                    *count_out = byte_length;
                }
                ok = true;
            }
        }
    }

    return(ok);
}


char *
encode_codepoint_to_locale(uint32_t codepoint) {

    char in_bytes[4];
    char out_bytes[16];
    char *in_ptr;
    char *out_ptr;
    char *result;
    size_t converted;
    size_t in_left;
    size_t out_left;
    size_t produced;

    //
    // Encodes a single Unicode code point into the user's active locale
    // codeset for initialize4_maps(). Returns a newly allocated NUL-terminated
    // byte string on an exact, lossless conversion, or NULL if the code point
    // cannot be represented in the user's locale.
    //
    // NOTE - POSIX iconv() returns the number of non-identical (replacement)
    // conversions when a valid input character lacks an exact counterpart in
    // the target codeset, or (size_t)-1 on error. Requiring converted == 0
    // guarantees lossy replacements are rejected so the caller can substitute
    // TEXT_unexpanded_string ("?" or "??") and preserve fixed column widths.
    //

    result = NULL;
    if (cd_from_utf32 != (iconv_t)-1) {
        iconv(cd_from_utf32, NULL, NULL, NULL, NULL);
        in_bytes[0] = (char)((codepoint >> 24) & 0xFFU);
        in_bytes[1] = (char)((codepoint >> 16) & 0xFFU);
        in_bytes[2] = (char)((codepoint >> 8) & 0xFFU);
        in_bytes[3] = (char)(codepoint & 0xFFU);

        in_ptr = in_bytes;
        in_left = sizeof(in_bytes);
        out_ptr = out_bytes;
        out_left = sizeof(out_bytes) - 1;

        converted = iconv(cd_from_utf32, &in_ptr, &in_left, &out_ptr, &out_left);
        if (converted == 0 && in_left == 0) {
            produced = (sizeof(out_bytes) - 1) - out_left;
            if (produced > 0) {
                result = xstrndup(out_bytes, produced);
            }
        }
    } else if (codepoint <= 0x7FU) {
        out_bytes[0] = (char)codepoint;
        result = xstrndup(out_bytes, 1);
    }

    return(result);
}


void
init_user_locale(void) {

    const char *codeset;

    //
    // Initializes locale support from the user's environment.
    //
    // NOTE - we intentionally set LC_ALL to "C" first and then activate only
    // LC_CTYPE from the environment (which consults LC_ALL, LC_CTYPE, and LANG
    // in standard POSIX precedence order). Keeping LC_COLLATE and LC_NUMERIC
    // pinned to "C" ensures POSIX <regex.h> character ranges like [a-z] always
    // match strict ASCII byte ranges while nl_langinfo(CODESET), mbrtowc(),
    // and iswprint() honor the user's character encoding.
    //

    setlocale(LC_ALL, "C");
    setlocale(LC_CTYPE, "");

    codeset = nl_langinfo(CODESET);
    if (codeset == NULL || codeset[0] == '\0') {
        codeset = "UTF-8";
    }
    user_codeset = xstrdup(codeset);

    cd_from_utf32 = iconv_open(user_codeset, "UTF-32BE");
    cd_to_utf32 = iconv_open("UTF-32BE", user_codeset);
}


bool
is_user_printable(const char *str) {

    mbstate_t state;
    wchar_t wc;
    const char *cursor;
    size_t consumed;
    size_t remaining;
    bool valid;

    //
    // Verifies that every character in a user-supplied prefix, separator, or
    // suffix decodes cleanly in the active locale and is classified as
    // printable by iswprint(). Empty strings are valid.
    //

    valid = false;
    if (str != NULL) {
        memset(&state, 0, sizeof(state));
        cursor = str;
        remaining = strlen(str);
        valid = true;

        while (remaining > 0) {
            consumed = mbrtowc(&wc, cursor, remaining, &state);
            if (consumed == (size_t)-1 || consumed == (size_t)-2 || consumed == 0) {
                valid = false;
                break;
            }
            if (!iswprint((wint_t)wc)) {
                valid = false;
                break;
            }
            cursor += consumed;
            remaining -= consumed;
        }

        if (valid && mbsinit(&state) == 0) {
            valid = false;
        }
    }

    return(valid);
}


int
locale_char_length(const char *str) {

    mbstate_t state;
    wchar_t wc;
    const char *cursor;
    size_t consumed;
    size_t remaining;
    int count;

    //
    // Counts characters (rather than raw UTF-8/multibyte strlen() bytes) in
    // the active locale so initialize1_fields() and initialize3_layout() keep
    // columns aligned when multibyte printable characters appear in prefixes,
    // separators, or suffixes.
    //

    count = 0;
    if (str != NULL && str[0] != '\0') {
        memset(&state, 0, sizeof(state));
        cursor = str;
        remaining = strlen(str);

        while (remaining > 0) {
            consumed = mbrtowc(&wc, cursor, remaining, &state);
            if (consumed == (size_t)-1 || consumed == (size_t)-2 || consumed == 0) {
                count += (int)remaining;
                break;
            }
            cursor += consumed;
            remaining -= consumed;
            count++;
        }
    }

    return(count);
}


const char *
path_basename(const char *path) {

    const char *base;
    const char *slash;

    //
    // Non-destructive basename extraction for argv[0] and __FILE__.
    //

    base = "bytedump-c";
    if (path != NULL && path[0] != '\0') {
        slash = strrchr(path, '/');
        if (slash != NULL && slash[1] != '\0') {
            base = slash + 1;
        } else if (slash == NULL) {
            base = path;
        }
    }

    return(base);
}


bool
path_is_directory(const char *path) {

    struct stat st;
    bool result;

    //
    // Returns true when path exists and refers to a directory (following
    // symlinks via stat(), matching Bash's -d and Java's File.isDirectory()).
    //

    result = false;
    if (path != NULL) {
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            result = true;
        }
    }

    return(result);
}


bool
path_is_readable(const char *path) {

    bool result;

    //
    // Returns true when path is accessible for reading by the current process.
    //

    result = false;
    if (path != NULL) {
        if (access(path, R_OK) == 0) {
            result = true;
        }
    }

    return(result);
}

///////////////////////////////////
//
// Memory and String Helpers
//
///////////////////////////////////

const char *
delimit(const char *str) {

    char *quoted;
    const char *result;

    //
    // Surrounds str with double quotes to visually isolate an offending token
    // in diagnostic messages. Backed by a small rotating slot ring so multiple
    // delimit*() calls in the same error argument list never overwrite each
    // other.
    //

    quoted = xasprintf("\"%s\"", (str != NULL) ? str : "");
    result = store_delimit_slot(quoted);

    return(result);
}


const char *
delimit_args(int count, char *const *args) {

    StringBuffer buffer;
    const char *result;
    const char *sep;
    char *quoted;
    int index;

    //
    // Joins count strings from args with a single space and surrounds the
    // combined list with one pair of double quotes (matching Java's
    // delimit(String... args), Bash's Delimit "$*", and Python's
    // delimit(list)).
    //

    sb_init(&buffer);
    sep = "";
    if (args != NULL) {
        for (index = 0; index < count; index++) {
            if (args[index] != NULL && args[index][0] != '\0') {
                sb_append(&buffer, sep);
                sb_append(&buffer, args[index]);
                sep = " ";
            }
        }
    }
    quoted = xasprintf("\"%s\"", (buffer.data != NULL) ? buffer.data : "");
    sb_free(&buffer);
    result = store_delimit_slot(quoted);

    return(result);
}


const char *
delimit_int(int64_t value) {

    char *quoted;
    const char *result;

    //
    // Formats a 64-bit integer surrounded by double quotes for diagnostic
    // messages (matching Java's delimit(int)).
    //

    quoted = xasprintf("\"%" PRId64 "\"", value);
    result = store_delimit_slot(quoted);

    return(result);
}


int
lookup_keyword(const char *target, const KeywordEntry *table, size_t count, int default_id) {

    size_t index;
    int result;

    //
    // Looks up target in a KeywordEntry dispatch table using exact case-
    // sensitive comparison and returns default_id if no entry matches. Linear
    // scan avoids requiring strict ASCII ordering of punctuation like '-' vs
    // '=' in option tables.
    //

    result = default_id;
    if (target != NULL && table != NULL) {
        for (index = 0; index < count; index++) {
            if (strcmp(target, table[index].name) == 0) {
                result = table[index].id;
                break;
            }
        }
    }

    return(result);
}


const char *
lookup_string(const char *key, const StringEntry *table, size_t count) {

    const char *result;
    size_t index;

    //
    // Looks up key in a key/value StringEntry table (such as ANSI_ESCAPE) and
    // returns the associated value pointer, or NULL when key is absent.
    // Returning "" (non-NULL) for reset entries distinguishes valid reset keys
    // from unrecognized attribute names.
    //

    result = NULL;
    if (key != NULL && table != NULL) {
        for (index = 0; index < count; index++) {
            if (strcmp(key, table[index].key) == 0) {
                result = table[index].value;
                break;
            }
        }
    }

    return(result);
}


void
sb_append(StringBuffer *sb, const char *str) {

    //
    // Appends a NUL-terminated string to sb.
    //

    if (sb != NULL && str != NULL) {
        sb_append_n(sb, str, strlen(str));
    }
}


void
sb_append_n(StringBuffer *sb, const char *data, size_t length) {

    size_t needed;
    size_t new_capacity;

    //
    // Appends length bytes from data to sb and maintains a trailing NUL byte.
    // Used to buffer the TEXT field in single-record dumps (--length=0) and to
    // assemble multi-line debug output.
    //

    if (sb != NULL && data != NULL && length > 0) {
        needed = sb->length + length + 1;
        if (needed > sb->capacity) {
            new_capacity = (sb->capacity > 0) ? sb->capacity : 256;
            while (new_capacity < needed) {
                new_capacity *= 2;
            }
            sb->data = xrealloc(sb->data, new_capacity);
            sb->capacity = new_capacity;
        }
        memcpy(sb->data + sb->length, data, length);
        sb->length += length;
        sb->data[sb->length] = '\0';
    }
}


void
sb_free(StringBuffer *sb) {

    //
    // Releases heap storage owned by sb and resets its fields.
    //

    if (sb != NULL) {
        free(sb->data);
        sb->data = NULL;
        sb->length = 0;
        sb->capacity = 0;
    }
}


void
sb_init(StringBuffer *sb) {

    //
    // Initializes an empty StringBuffer.
    //

    if (sb != NULL) {
        sb->data = NULL;
        sb->length = 0;
        sb->capacity = 0;
    }
}


char *
spaces_string(int count) {

    char *result;
    size_t length;

    //
    // Returns a newly allocated string of count ASCII space characters (or an
    // empty string if count <= 0).
    //

    length = (count > 0) ? (size_t)count : 0;
    result = xmalloc(length + 1);
    if (length > 0) {
        memset(result, ' ', length);
    }
    result[length] = '\0';

    return(result);
}


char *
string_to_literal(const char *source, bool quote) {

    StringBuffer buffer;
    const char *cursor;
    char *result;
    char ch;

    //
    // Escapes control characters, quotes, and backslashes in source (mirroring
    // StringTo.literal() in StringTo.java) so settings like
    // DUMP_record_separator="\n" stay on a single line in --debug=settings.
    //

    sb_init(&buffer);
    if (quote) {
        sb_append_n(&buffer, "\"", 1);
    }
    if (source != NULL) {
        for (cursor = source; *cursor != '\0'; cursor++) {
            ch = *cursor;
            if (ch == '"') {
                sb_append_n(&buffer, "\\\"", 2);
            } else if (ch == '\\') {
                sb_append_n(&buffer, "\\\\", 2);
            } else if (ch == '\n') {
                sb_append_n(&buffer, "\\n", 2);
            } else if (ch == '\t') {
                sb_append_n(&buffer, "\\t", 2);
            } else if (ch == '\r') {
                sb_append_n(&buffer, "\\r", 2);
            } else if (ch == '\f') {
                sb_append_n(&buffer, "\\f", 2);
            } else {
                sb_append_n(&buffer, &ch, 1);
            }
        }
    }
    if (quote) {
        sb_append_n(&buffer, "\"", 1);
    }

    result = (buffer.data != NULL) ? buffer.data : xstrdup("");

    return(result);
}


char *
trim_whitespace(const char *str) {

    const char *end;
    const char *start;
    char *result;

    //
    // Returns a newly allocated copy of str with leading and trailing spaces
    // and tabs removed.
    //

    if (str != NULL) {
        start = str;
        while (*start == ' ' || *start == '\t') {
            start++;
        }
        end = start + strlen(start);
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
            end--;
        }
        result = xstrndup(start, (size_t)(end - start));
    } else {
        result = xstrdup("");
    }

    return(result);
}


char *
xasprintf(const char *fmt, ...) {

    va_list args;
    va_list args_copy;
    char *buffer;
    int needed;
    int written;

    //
    // Portable C11 two-pass vasprintf equivalent using standard vsnprintf().
    //

    va_start(args, fmt);
    va_copy(args_copy, args);
    needed = vsnprintf(NULL, 0, fmt, args_copy);
    va_end(args_copy);

    if (needed < 0) {
        va_end(args);
        internal_error("failed to measure formatted string length");
    }

    buffer = xmalloc((size_t)needed + 1);
    written = vsnprintf(buffer, (size_t)needed + 1, fmt, args);
    va_end(args);

    if (written < 0) {
        free(buffer);
        internal_error("failed to format string");
    }

    return(buffer);
}


void *
xcalloc(size_t count, size_t size) {

    void *ptr;
    size_t safe_count;
    size_t safe_size;

    //
    // Checked calloc() wrapper that never passes a zero byte request.
    //

    safe_count = (count > 0) ? count : 1;
    safe_size = (size > 0) ? size : 1;
    ptr = calloc(safe_count, safe_size);
    if (ptr == NULL) {
        internal_error("out of memory allocating %zu elements of %zu bytes", count, size);
    }

    return(ptr);
}


void *
xmalloc(size_t size) {

    void *ptr;
    size_t safe_size;

    //
    // Checked malloc() wrapper.
    //

    safe_size = (size > 0) ? size : 1;
    ptr = malloc(safe_size);
    if (ptr == NULL) {
        internal_error("out of memory allocating %zu bytes", size);
    }

    return(ptr);
}


void *
xrealloc(void *ptr, size_t size) {

    void *new_ptr;
    size_t safe_size;

    //
    // Checked realloc() wrapper.
    //

    safe_size = (size > 0) ? size : 1;
    new_ptr = realloc(ptr, safe_size);
    if (new_ptr == NULL) {
        internal_error("out of memory reallocating %zu bytes", size);
    }

    return(new_ptr);
}


char *
xstrdup(const char *str) {

    char *copy;
    size_t length;

    //
    // Checked strdup() wrapper.
    //

    if (str == NULL) {
        internal_error("cannot duplicate a NULL string");
    }
    length = strlen(str);
    copy = xmalloc(length + 1);
    memcpy(copy, str, length + 1);

    return(copy);
}


char *
xstrndup(const char *str, size_t length) {

    char *copy;

    //
    // Checked strndup() wrapper that copies exactly length bytes and appends a
    // NUL terminator.
    //

    if (str == NULL) {
        internal_error("cannot duplicate a NULL slice");
    }
    copy = xmalloc(length + 1);
    if (length > 0) {
        memcpy(copy, str, length);
    }
    copy[length] = '\0';

    return(copy);
}

///////////////////////////////////
//
// Numeric Parsing Helpers
//
///////////////////////////////////

int
parse_bounded_int(const char *literal, int min, int max, int fail) {

    int64_t parsed;
    int result;

    //
    // Converts a C-style integer literal (decimal, hex, octal, or binary) into
    // an int within [min, max], returning fail on syntax error or overflow.
    //

    parsed = parse_bounded_int64(literal, (int64_t)min, (int64_t)max, (int64_t)INT_MIN - 1);
    if (parsed >= (int64_t)min && parsed <= (int64_t)max) {
        result = (int)parsed;
    } else {
        result = fail;
    }

    return(result);
}


int64_t
parse_bounded_int64(const char *literal, int64_t min, int64_t max, int64_t fail) {

    const char *cursor;
    const char *digits;
    char *endptr;
    unsigned long long limit;
    unsigned long long raw;
    int64_t result;
    int64_t value;
    int radix;
    bool negative;
    bool valid;
    bool zero_only;

    //
    // Mirrors StringTo.boundedLong() from StringTo.java: accepts optional
    // leading sign followed by all zeros, nonzero-leading decimal, 0x/0X hex,
    // 0-leading octal, or 0b/0B binary digits, and ensures the parsed value
    // lies in [min, max].
    //

    result = fail;
    if (literal != NULL && literal[0] != '\0') {
        cursor = literal;
        negative = false;
        if (*cursor == '-' || *cursor == '+') {
            negative = (*cursor == '-');
            cursor++;
        }

        valid = false;
        zero_only = false;
        radix = 10;
        digits = cursor;

        if (*cursor != '\0') {
            if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
                radix = 16;
                digits = cursor + 2;
                valid = has_valid_digits(digits, 16);
            } else if (cursor[0] == '0' && (cursor[1] == 'b' || cursor[1] == 'B')) {
                radix = 2;
                digits = cursor + 2;
                valid = has_valid_digits(digits, 2);
            } else if (cursor[0] == '0') {
                while (*cursor == '0') {
                    cursor++;
                }
                if (*cursor == '\0') {
                    zero_only = true;
                    valid = true;
                } else {
                    radix = 8;
                    valid = has_valid_digits(digits, 8);
                }
            } else if (cursor[0] >= '1' && cursor[0] <= '9') {
                radix = 10;
                valid = has_valid_digits(digits, 10);
            }
        }

        if (valid) {
            if (zero_only) {
                value = 0;
                if (value >= min && value <= max) {
                    result = value;
                }
            } else {
                errno = 0;
                raw = strtoull(digits, &endptr, radix);
                limit = negative
                    ? ((unsigned long long)INT64_MAX + 1ULL)
                    : (unsigned long long)INT64_MAX;
                if (errno == 0 && *endptr == '\0' && raw <= limit) {
                    if (negative) {
                        if (raw == (unsigned long long)INT64_MAX + 1ULL) {
                            value = INT64_MIN;
                        } else {
                            value = -(int64_t)raw;
                        }
                    } else {
                        value = (int64_t)raw;
                    }
                    if (value >= min && value <= max) {
                        result = value;
                    }
                }
            }
        }
    }

    return(result);
}


int
parse_decimal_int(const char *literal) {

    char *endptr;
    unsigned long long raw;
    int result;

    //
    // Parses an unsigned base-10 integer string (including zero-prefixed width
    // specifications such as "08" in --addr=hex:08) into [0, INT_MAX],
    // returning -1 on overflow or invalid syntax.
    //

    result = -1;
    if (has_valid_digits(literal, 10)) {
        errno = 0;
        raw = strtoull(literal, &endptr, 10);
        if (errno == 0 && *endptr == '\0' && raw <= (unsigned long long)INT_MAX) {
            result = (int)raw;
        }
    }

    return(result);
}


int
parse_selector_int(const char *digits, int radix) {

    char *endptr;
    unsigned long long raw;
    int result;

    //
    // Parses an already regex-validated digit sequence in base 8, 10, or 16
    // for byte_selector(), saturating values >= 256 (including overflow) to
    // 256 because selector integers and range portions outside [0, 255] are
    // ignored by specification.
    //

    result = 256;
    if (digits != NULL && digits[0] != '\0') {
        errno = 0;
        raw = strtoull(digits, &endptr, radix);
        if (errno == 0 && *endptr == '\0' && raw < 256ULL) {
            result = (int)raw;
        }
    }

    return(result);
}


int
parse_unsigned_int(const char *literal) {

    //
    // Convenience wrapper matching StringTo.unsignedInt() -> [0, INT_MAX].
    //

    return(parse_bounded_int(literal, 0, INT_MAX, -1));
}


int64_t
parse_unsigned_int64(const char *literal) {

    //
    // Convenience wrapper for 64-bit stream counts and offsets -> [0, INT64_MAX].
    //

    return(parse_bounded_int64(literal, 0, INT64_MAX, -1));
}

///////////////////////////////////
//
// Private Helpers
//
///////////////////////////////////

static int
compare_setting_entries(const void *left, const void *right) {

    const SettingEntry *entry_a;
    const SettingEntry *entry_b;

    //
    // qsort() comparator sorting SettingEntry pointers by variable name.
    //

    entry_a = *(const SettingEntry *const *)left;
    entry_b = *(const SettingEntry *const *)right;

    return(strcmp(entry_a->name, entry_b->name));
}


static bool
has_valid_digits(const char *digits, int radix) {

    const char *cursor;
    unsigned char ch;
    bool ok;
    bool valid;

    //
    // Confirms digits contains at least one character and every character is a
    // valid ASCII digit in radix (2, 8, 10, or 16).
    //

    valid = false;
    if (digits != NULL && digits[0] != '\0') {
        valid = true;
        for (cursor = digits; *cursor != '\0'; cursor++) {
            ch = (unsigned char)*cursor;
            if (radix == 2) {
                ok = (ch == '0' || ch == '1');
            } else if (radix == 8) {
                ok = (ch >= '0' && ch <= '7');
            } else if (radix == 10) {
                ok = (ch >= '0' && ch <= '9');
            } else if (radix == 16) {
                ok = ((ch >= '0' && ch <= '9') ||
                      (ch >= 'a' && ch <= 'f') ||
                      (ch >= 'A' && ch <= 'F'));
            } else {
                ok = false;
            }
            if (!ok) {
                valid = false;
                break;
            }
        }
    }

    return(valid);
}


static const char *
store_delimit_slot(char *allocated) {

    const char *result;

    //
    // Places allocated into the next slot of delimit_ring, freeing any older
    // string occupying that slot.
    //

    free(delimit_ring[delimit_ring_index]);
    delimit_ring[delimit_ring_index] = allocated;
    result = allocated;
    delimit_ring_index = (delimit_ring_index + 1) % DELIMIT_RING_SIZE;

    return(result);
}

