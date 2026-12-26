/*
 * Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)
 * SPDX-License-Identifier: MIT
 *
 * A C11/POSIX translation of the Bash, Java, and Python implementations of the
 * bytedump utility. Like the Java and Python versions, this program reads raw
 * input bytes directly and generates every dump itself without relying on xxd
 * or any other external program.
 *
 * Just like the Bash and Java versions, the source code is structured so that
 * reading one implementation helps clarify the others. Here are a few design
 * choices you will notice if you dig into this file:
 *
 *   About Locales and Encodings
 *      In C, locale state is process-wide and defaults to the "C" locale until
 *      setlocale() is called. During startup, setup() calls init_user_locale()
 *      (in util.c), which pins LC_ALL to "C" and then activates only LC_CTYPE
 *      from the user's environment. Keeping LC_COLLATE and LC_NUMERIC in the
 *      "C" locale ensures POSIX <regex.h> character ranges such as [a-z] match
 *      strict ASCII ranges, while nl_langinfo(CODESET), mbrtowc(), iswprint(),
 *      and iconv() honor the user's character encoding (UTF-8, ASCII/"C", or
 *      single-byte encodings such as ISO-8859-1 and ISO-8859-15).
 *
 *      Entries in the *_TEXT_MAP arrays delay Unicode expansion by storing
 *      literal "\\uXXXX" strings. During initialize4_maps(), each code point
 *      is converted to the active locale via iconv(). When a code point has no
 *      exact representation in the user's locale, the entire table entry is
 *      replaced with TEXT_unexpanded_string ("?" for 1-character styles, "??"
 *      for 2-character styles) so every column preserves its fixed character
 *      width. User-supplied prefixes, separators, and suffixes are likewise
 *      validated and measured in locale characters rather than strlen() bytes.
 *
 *   About Regular Expressions
 *      To keep option and selector parsing visually aligned across Bash, Java,
 *      Python, and C, command line arguments and byte selectors are parsed
 *      with portable POSIX Extended Regular Expressions (REG_EXTENDED) via
 *      regex_manager.c rather than getopt(). Character classes that behave
 *      inconsistently across regex engines are written as explicit ASCII
 *      ranges or character lists, while locale-dependent printability checks
 *      for prefixes, separators, and suffixes are delegated to mbrtowc() and
 *      iswprint().
 *
 *   Source Guide
 *      All top-level headings listed below match the section banners that mark
 *      where each part of this source file begins:
 *
 *      Program Settings      - Metadata, dump/field/debug globals, settings
 *                              introspection table, hardcoded *_TEXT_MAP and
 *                              *_BYTE_MAP tables, ANSI_ESCAPE, and option IDs.
 *      Function Declarations - Static prototypes in case-independent
 *                              alphabetical order.
 *      ByteDump Functions    - Core workflow functions arranged in case-
 *                              independent alphabetical order.
 */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bytedump_help.h"
#include "regex_manager.h"
#include "util.h"

///////////////////////////////////
//
// Program Settings
//
///////////////////////////////////

//
// Program information.
//

static const char *PROGRAM_VERSION = "0.9";
static const char *PROGRAM_DESCRIPTION = "C reproduction of the Java bytedump program";
static const char *PROGRAM_COPYRIGHT = "Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)";
static const char *PROGRAM_LICENSE = "SPDX-License-Identifier: MIT";
static const char *PROGRAM_NAME = "bytedump-c";
static const char *PROGRAM_USAGE = "Usage: bytedump-c [OPTIONS] [FILE|-]";

//
// The next group of global variables correspond to the elements that the Bash
// version of bytedump managed in the SCRIPT_STRINGS associative array and that
// ByteDump.java declared as typed static fields by replacing periods in the
// SCRIPT_STRINGS keys with underscores. Preserving those names makes it easy
// to connect variables across implementations and inspect them via
// --debug=settings.
//

//
// Overall dump settings. DUMP_input_read, DUMP_input_start, and
// DUMP_output_start use 64-bit signed integers so --read and --start stream
// arbitrarily large files while keeping DUMP_input_maxbuf = 0xFFFF for chunked
// I/O and --debug=settings parity.
//

static int DUMP_field_flags = 0;
static int DUMP_input_maxbuf = 0xFFFF;
static int64_t DUMP_input_read = 0;
static int64_t DUMP_input_start = 0;
static const char *DUMP_layout = "WIDE";
static const char *DUMP_layout_default = "WIDE";
static int64_t DUMP_output_start = 0;
static int DUMP_record_length = 16;
static int DUMP_record_length_limit = 4096;
static const char *DUMP_record_separator = "\n";
static const char *DUMP_unexpanded_char = "?";

//
// Values associated with the ADDR, BYTE, and TEXT fields in our dump. Some of
// them are changed by command line options, while many others are used or set
// by the initialization code that runs after all of the options are processed.
//

static const char *ADDR_output = "HEX-LOWER";
static int ADDR_digits = 0;
static int ADDR_field_flag = 0x01;
static const char *ADDR_field_separator = " ";
static int ADDR_field_separator_size = 1;
static const char *ADDR_format = "";
static const char *ADDR_format_width = "";
static const char *ADDR_format_width_default = "6";
static const char *ADDR_format_width_default_xxd = "08";
static int ADDR_format_width_limit = 0;
static const char *ADDR_padding = " ";
static const char *ADDR_prefix = "";
static int ADDR_prefix_size = 0;
static int ADDR_radix = -1;
static const char *ADDR_suffix = ":";
static int ADDR_suffix_size = 1;

static const char *BYTE_output = "HEX-LOWER";
static int BYTE_digits_per_octet = -1;
static int BYTE_field_flag = 0x02;
static const char *BYTE_field_separator = "  ";
static int BYTE_field_width = 0;
static const char *BYTE_indent = "";
static const char *BYTE_map = "";
static const char *BYTE_prefix = "";
static int BYTE_prefix_size = 0;
static const char *BYTE_separator = " ";
static int BYTE_separator_size = 1;
static const char *BYTE_suffix = "";
static int BYTE_suffix_size = 0;

static const char *TEXT_output = "ASCII";
static int TEXT_chars_per_octet = -1;
static int TEXT_field_flag = 0x04;
static const char *TEXT_indent = "";
static const char *TEXT_map = "";
static const char *TEXT_prefix = "";
static int TEXT_prefix_size = 0;
static const char *TEXT_separator = "";
static int TEXT_separator_size = 0;
static const char *TEXT_suffix = "";
static int TEXT_suffix_size = 0;
static const char *TEXT_unexpanded_string = "";

//
// Debugging keys that can be changed by command line options. None of them are
// officially documented, but they are occasionally referenced in source code
// comments.
//

static bool DEBUG_addresses = false;
static bool DEBUG_background = false;
static bool DEBUG_bytemap = false;
static bool DEBUG_foreground = false;
static bool DEBUG_settings = false;
static const char *DEBUG_settings_prefixes = "DUMP ADDR BYTE TEXT DEBUG PROGRAM";
static bool DEBUG_textmap = false;

//
// Registration table used by dump_debug_settings() (in util.c) when
// --debug=settings is requested on the command line, replacing the runtime
// reflection used in ByteDump.java and bytedump-python.py.
//

static const SettingEntry SETTINGS_TABLE[] = {
    { "PROGRAM_COPYRIGHT", SETTING_STRING, &PROGRAM_COPYRIGHT },
    { "PROGRAM_DESCRIPTION", SETTING_STRING, &PROGRAM_DESCRIPTION },
    { "PROGRAM_LICENSE", SETTING_STRING, &PROGRAM_LICENSE },
    { "PROGRAM_NAME", SETTING_STRING, &PROGRAM_NAME },
    { "PROGRAM_USAGE", SETTING_STRING, &PROGRAM_USAGE },
    { "PROGRAM_VERSION", SETTING_STRING, &PROGRAM_VERSION },

    { "DUMP_field_flags", SETTING_INT, &DUMP_field_flags },
    { "DUMP_input_maxbuf", SETTING_INT, &DUMP_input_maxbuf },
    { "DUMP_input_read", SETTING_INT64, &DUMP_input_read },
    { "DUMP_input_start", SETTING_INT64, &DUMP_input_start },
    { "DUMP_layout", SETTING_STRING, &DUMP_layout },
    { "DUMP_layout_default", SETTING_STRING, &DUMP_layout_default },
    { "DUMP_output_start", SETTING_INT64, &DUMP_output_start },
    { "DUMP_record_length", SETTING_INT, &DUMP_record_length },
    { "DUMP_record_length_limit", SETTING_INT, &DUMP_record_length_limit },
    { "DUMP_record_separator", SETTING_STRING, &DUMP_record_separator },
    { "DUMP_unexpanded_char", SETTING_STRING, &DUMP_unexpanded_char },

    { "ADDR_digits", SETTING_INT, &ADDR_digits },
    { "ADDR_field_flag", SETTING_INT, &ADDR_field_flag },
    { "ADDR_field_separator", SETTING_STRING, &ADDR_field_separator },
    { "ADDR_field_separator_size", SETTING_INT, &ADDR_field_separator_size },
    { "ADDR_format", SETTING_STRING, &ADDR_format },
    { "ADDR_format_width", SETTING_STRING, &ADDR_format_width },
    { "ADDR_format_width_default", SETTING_STRING, &ADDR_format_width_default },
    { "ADDR_format_width_default_xxd", SETTING_STRING, &ADDR_format_width_default_xxd },
    { "ADDR_format_width_limit", SETTING_INT, &ADDR_format_width_limit },
    { "ADDR_output", SETTING_STRING, &ADDR_output },
    { "ADDR_padding", SETTING_STRING, &ADDR_padding },
    { "ADDR_prefix", SETTING_STRING, &ADDR_prefix },
    { "ADDR_prefix_size", SETTING_INT, &ADDR_prefix_size },
    { "ADDR_radix", SETTING_INT, &ADDR_radix },
    { "ADDR_suffix", SETTING_STRING, &ADDR_suffix },
    { "ADDR_suffix_size", SETTING_INT, &ADDR_suffix_size },

    { "BYTE_digits_per_octet", SETTING_INT, &BYTE_digits_per_octet },
    { "BYTE_field_flag", SETTING_INT, &BYTE_field_flag },
    { "BYTE_field_separator", SETTING_STRING, &BYTE_field_separator },
    { "BYTE_field_width", SETTING_INT, &BYTE_field_width },
    { "BYTE_indent", SETTING_STRING, &BYTE_indent },
    { "BYTE_map", SETTING_STRING, &BYTE_map },
    { "BYTE_output", SETTING_STRING, &BYTE_output },
    { "BYTE_prefix", SETTING_STRING, &BYTE_prefix },
    { "BYTE_prefix_size", SETTING_INT, &BYTE_prefix_size },
    { "BYTE_separator", SETTING_STRING, &BYTE_separator },
    { "BYTE_separator_size", SETTING_INT, &BYTE_separator_size },
    { "BYTE_suffix", SETTING_STRING, &BYTE_suffix },
    { "BYTE_suffix_size", SETTING_INT, &BYTE_suffix_size },

    { "TEXT_chars_per_octet", SETTING_INT, &TEXT_chars_per_octet },
    { "TEXT_field_flag", SETTING_INT, &TEXT_field_flag },
    { "TEXT_indent", SETTING_STRING, &TEXT_indent },
    { "TEXT_map", SETTING_STRING, &TEXT_map },
    { "TEXT_output", SETTING_STRING, &TEXT_output },
    { "TEXT_prefix", SETTING_STRING, &TEXT_prefix },
    { "TEXT_prefix_size", SETTING_INT, &TEXT_prefix_size },
    { "TEXT_separator", SETTING_STRING, &TEXT_separator },
    { "TEXT_separator_size", SETTING_INT, &TEXT_separator_size },
    { "TEXT_suffix", SETTING_STRING, &TEXT_suffix },
    { "TEXT_suffix_size", SETTING_INT, &TEXT_suffix_size },
    { "TEXT_unexpanded_string", SETTING_STRING, &TEXT_unexpanded_string },

    { "DEBUG_addresses", SETTING_BOOL, &DEBUG_addresses },
    { "DEBUG_background", SETTING_BOOL, &DEBUG_background },
    { "DEBUG_bytemap", SETTING_BOOL, &DEBUG_bytemap },
    { "DEBUG_foreground", SETTING_BOOL, &DEBUG_foreground },
    { "DEBUG_settings", SETTING_BOOL, &DEBUG_settings },
    { "DEBUG_settings_prefixes", SETTING_STRING, &DEBUG_settings_prefixes },
    { "DEBUG_textmap", SETTING_BOOL, &DEBUG_textmap }
};

//
// Dumps that this program produces never depend on an external program to
// generate any part of the final output. That means we almost always need TEXT
// and BYTE field mapping arrays unless one of those fields is explicitly hidden
// by command line options.
//
// In the TEXT field mapping arrays below, two backslashes introduce each
// "\\uXXXX" sequence so the C compiler stores the literal characters '\', 'u',
// and the four hex digits rather than converting universal character names at
// compile time. Delaying expansion until initialize4_maps() runs lets us check
// each code point against the user's active runtime locale (for example, UTF-8
// vs LC_ALL=C vs ISO-8859-15) and replace unencodable entries as a whole with
// TEXT_unexpanded_string ("?" or "??") so column alignment never breaks.
//

//
// The ASCII_TEXT_MAP mapping array is designed to reproduce the ASCII text
// output that xxd (and other similar programs) generate. Unprintable ASCII
// characters and all bytes with their top bit set are represented by a period
// in the TEXT field.
//

static const char *const ASCII_TEXT_MAP[256] = {
    //
    // Basic Latin Block (ASCII)
    //

       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",

    "\\u0020",  "\\u0021",  "\\u0022",  "\\u0023",  "\\u0024",  "\\u0025",  "\\u0026",  "\\u0027",
    "\\u0028",  "\\u0029",  "\\u002A",  "\\u002B",  "\\u002C",  "\\u002D",  "\\u002E",  "\\u002F",
    "\\u0030",  "\\u0031",  "\\u0032",  "\\u0033",  "\\u0034",  "\\u0035",  "\\u0036",  "\\u0037",
    "\\u0038",  "\\u0039",  "\\u003A",  "\\u003B",  "\\u003C",  "\\u003D",  "\\u003E",  "\\u003F",
    "\\u0040",  "\\u0041",  "\\u0042",  "\\u0043",  "\\u0044",  "\\u0045",  "\\u0046",  "\\u0047",
    "\\u0048",  "\\u0049",  "\\u004A",  "\\u004B",  "\\u004C",  "\\u004D",  "\\u004E",  "\\u004F",
    "\\u0050",  "\\u0051",  "\\u0052",  "\\u0053",  "\\u0054",  "\\u0055",  "\\u0056",  "\\u0057",
    "\\u0058",  "\\u0059",  "\\u005A",  "\\u005B",  "\\u005C",  "\\u005D",  "\\u005E",  "\\u005F",
    "\\u0060",  "\\u0061",  "\\u0062",  "\\u0063",  "\\u0064",  "\\u0065",  "\\u0066",  "\\u0067",
    "\\u0068",  "\\u0069",  "\\u006A",  "\\u006B",  "\\u006C",  "\\u006D",  "\\u006E",  "\\u006F",
    "\\u0070",  "\\u0071",  "\\u0072",  "\\u0073",  "\\u0074",  "\\u0075",  "\\u0076",  "\\u0077",
    "\\u0078",  "\\u0079",  "\\u007A",  "\\u007B",  "\\u007C",  "\\u007D",  "\\u007E",     ".",

    //
    // Latin-1 Supplement Block
    //

       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",

       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        "."
};

//
// The UNICODE_TEXT_MAP mapping array is a modified version of the ASCII mapping
// array that expands the collection of bytes displayed by unique single
// character strings to the printable characters in Unicode's Latin-1 Supplement
// Block. All control characters are displayed using the string ".", exactly the
// way they're handled in the ASCII_TEXT_MAP mapping array.
//
// NOTE - non-ASCII control characters were initially displayed in the Bash
// prototype using ":", but it just meant periods and colons in the TEXT field
// still required checking the BYTE field to see which control byte appeared.
//

static const char *const UNICODE_TEXT_MAP[256] = {
    //
    // Basic Latin Block (ASCII)
    //

       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",

    "\\u0020",  "\\u0021",  "\\u0022",  "\\u0023",  "\\u0024",  "\\u0025",  "\\u0026",  "\\u0027",
    "\\u0028",  "\\u0029",  "\\u002A",  "\\u002B",  "\\u002C",  "\\u002D",  "\\u002E",  "\\u002F",
    "\\u0030",  "\\u0031",  "\\u0032",  "\\u0033",  "\\u0034",  "\\u0035",  "\\u0036",  "\\u0037",
    "\\u0038",  "\\u0039",  "\\u003A",  "\\u003B",  "\\u003C",  "\\u003D",  "\\u003E",  "\\u003F",
    "\\u0040",  "\\u0041",  "\\u0042",  "\\u0043",  "\\u0044",  "\\u0045",  "\\u0046",  "\\u0047",
    "\\u0048",  "\\u0049",  "\\u004A",  "\\u004B",  "\\u004C",  "\\u004D",  "\\u004E",  "\\u004F",
    "\\u0050",  "\\u0051",  "\\u0052",  "\\u0053",  "\\u0054",  "\\u0055",  "\\u0056",  "\\u0057",
    "\\u0058",  "\\u0059",  "\\u005A",  "\\u005B",  "\\u005C",  "\\u005D",  "\\u005E",  "\\u005F",
    "\\u0060",  "\\u0061",  "\\u0062",  "\\u0063",  "\\u0064",  "\\u0065",  "\\u0066",  "\\u0067",
    "\\u0068",  "\\u0069",  "\\u006A",  "\\u006B",  "\\u006C",  "\\u006D",  "\\u006E",  "\\u006F",
    "\\u0070",  "\\u0071",  "\\u0072",  "\\u0073",  "\\u0074",  "\\u0075",  "\\u0076",  "\\u0077",
    "\\u0078",  "\\u0079",  "\\u007A",  "\\u007B",  "\\u007C",  "\\u007D",  "\\u007E",     ".",

    //
    // Latin-1 Supplement Block
    //

       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",

    "\\u00A0",  "\\u00A1",  "\\u00A2",  "\\u00A3",  "\\u00A4",  "\\u00A5",  "\\u00A6",  "\\u00A7",
    "\\u00A8",  "\\u00A9",  "\\u00AA",  "\\u00AB",  "\\u00AC",  "\\u00AD",  "\\u00AE",  "\\u00AF",
    "\\u00B0",  "\\u00B1",  "\\u00B2",  "\\u00B3",  "\\u00B4",  "\\u00B5",  "\\u00B6",  "\\u00B7",
    "\\u00B8",  "\\u00B9",  "\\u00BA",  "\\u00BB",  "\\u00BC",  "\\u00BD",  "\\u00BE",  "\\u00BF",
    "\\u00C0",  "\\u00C1",  "\\u00C2",  "\\u00C3",  "\\u00C4",  "\\u00C5",  "\\u00C6",  "\\u00C7",
    "\\u00C8",  "\\u00C9",  "\\u00CA",  "\\u00CB",  "\\u00CC",  "\\u00CD",  "\\u00CE",  "\\u00CF",
    "\\u00D0",  "\\u00D1",  "\\u00D2",  "\\u00D3",  "\\u00D4",  "\\u00D5",  "\\u00D6",  "\\u00D7",
    "\\u00D8",  "\\u00D9",  "\\u00DA",  "\\u00DB",  "\\u00DC",  "\\u00DD",  "\\u00DE",  "\\u00DF",
    "\\u00E0",  "\\u00E1",  "\\u00E2",  "\\u00E3",  "\\u00E4",  "\\u00E5",  "\\u00E6",  "\\u00E7",
    "\\u00E8",  "\\u00E9",  "\\u00EA",  "\\u00EB",  "\\u00EC",  "\\u00ED",  "\\u00EE",  "\\u00EF",
    "\\u00F0",  "\\u00F1",  "\\u00F2",  "\\u00F3",  "\\u00F4",  "\\u00F5",  "\\u00F6",  "\\u00F7",
    "\\u00F8",  "\\u00F9",  "\\u00FA",  "\\u00FB",  "\\u00FC",  "\\u00FD",  "\\u00FE",  "\\u00FF"
};

//
// The CARET_TEXT_MAP mapping array maps bytes into printable two character
// strings that can be used in the TEXT field display. The two character strings
// assigned to bytes that are Unicode C0 and C1 control codes (and DEL) start
// with a caret (^) and end with a printable character that's selected using:
//
//       Unicode C0 and DEL: (byte + 0x40) % 0x80
//               Unicode C1: (byte + 0x40) % 0x80 + 0x80
//
// The rest of the bytes in the array are printable and the string assigned to
// each one starts with a space and ends with the Unicode character that
// represents that byte. The extension of "caret notation" beyond the ASCII
// block seems reasonable, but as far as I know it's just my own convention.
//

static const char *const CARET_TEXT_MAP[256] = {
    //
    // Basic Latin Block (ASCII)
    //

    "^\\u0040",  "^\\u0041",  "^\\u0042",  "^\\u0043",  "^\\u0044",  "^\\u0045",  "^\\u0046",  "^\\u0047",
    "^\\u0048",  "^\\u0049",  "^\\u004A",  "^\\u004B",  "^\\u004C",  "^\\u004D",  "^\\u004E",  "^\\u004F",
    "^\\u0050",  "^\\u0051",  "^\\u0052",  "^\\u0053",  "^\\u0054",  "^\\u0055",  "^\\u0056",  "^\\u0057",
    "^\\u0058",  "^\\u0059",  "^\\u005A",  "^\\u005B",  "^\\u005C",  "^\\u005D",  "^\\u005E",  "^\\u005F",

    " \\u0020",  " \\u0021",  " \\u0022",  " \\u0023",  " \\u0024",  " \\u0025",  " \\u0026",  " \\u0027",
    " \\u0028",  " \\u0029",  " \\u002A",  " \\u002B",  " \\u002C",  " \\u002D",  " \\u002E",  " \\u002F",
    " \\u0030",  " \\u0031",  " \\u0032",  " \\u0033",  " \\u0034",  " \\u0035",  " \\u0036",  " \\u0037",
    " \\u0038",  " \\u0039",  " \\u003A",  " \\u003B",  " \\u003C",  " \\u003D",  " \\u003E",  " \\u003F",
    " \\u0040",  " \\u0041",  " \\u0042",  " \\u0043",  " \\u0044",  " \\u0045",  " \\u0046",  " \\u0047",
    " \\u0048",  " \\u0049",  " \\u004A",  " \\u004B",  " \\u004C",  " \\u004D",  " \\u004E",  " \\u004F",
    " \\u0050",  " \\u0051",  " \\u0052",  " \\u0053",  " \\u0054",  " \\u0055",  " \\u0056",  " \\u0057",
    " \\u0058",  " \\u0059",  " \\u005A",  " \\u005B",  " \\u005C",  " \\u005D",  " \\u005E",  " \\u005F",
    " \\u0060",  " \\u0061",  " \\u0062",  " \\u0063",  " \\u0064",  " \\u0065",  " \\u0066",  " \\u0067",
    " \\u0068",  " \\u0069",  " \\u006A",  " \\u006B",  " \\u006C",  " \\u006D",  " \\u006E",  " \\u006F",
    " \\u0070",  " \\u0071",  " \\u0072",  " \\u0073",  " \\u0074",  " \\u0075",  " \\u0076",  " \\u0077",
    " \\u0078",  " \\u0079",  " \\u007A",  " \\u007B",  " \\u007C",  " \\u007D",  " \\u007E",  "^\\u003F",

    //
    // Latin-1 Supplement Block
    //

    "^\\u00C0",  "^\\u00C1",  "^\\u00C2",  "^\\u00C3",  "^\\u00C4",  "^\\u00C5",  "^\\u00C6",  "^\\u00C7",
    "^\\u00C8",  "^\\u00C9",  "^\\u00CA",  "^\\u00CB",  "^\\u00CC",  "^\\u00CD",  "^\\u00CE",  "^\\u00CF",
    "^\\u00D0",  "^\\u00D1",  "^\\u00D2",  "^\\u00D3",  "^\\u00D4",  "^\\u00D5",  "^\\u00D6",  "^\\u00D7",
    "^\\u00D8",  "^\\u00D9",  "^\\u00DA",  "^\\u00DB",  "^\\u00DC",  "^\\u00DD",  "^\\u00DE",  "^\\u00DF",

    " \\u00A0",  " \\u00A1",  " \\u00A2",  " \\u00A3",  " \\u00A4",  " \\u00A5",  " \\u00A6",  " \\u00A7",
    " \\u00A8",  " \\u00A9",  " \\u00AA",  " \\u00AB",  " \\u00AC",  " \\u00AD",  " \\u00AE",  " \\u00AF",
    " \\u00B0",  " \\u00B1",  " \\u00B2",  " \\u00B3",  " \\u00B4",  " \\u00B5",  " \\u00B6",  " \\u00B7",
    " \\u00B8",  " \\u00B9",  " \\u00BA",  " \\u00BB",  " \\u00BC",  " \\u00BD",  " \\u00BE",  " \\u00BF",
    " \\u00C0",  " \\u00C1",  " \\u00C2",  " \\u00C3",  " \\u00C4",  " \\u00C5",  " \\u00C6",  " \\u00C7",
    " \\u00C8",  " \\u00C9",  " \\u00CA",  " \\u00CB",  " \\u00CC",  " \\u00CD",  " \\u00CE",  " \\u00CF",
    " \\u00D0",  " \\u00D1",  " \\u00D2",  " \\u00D3",  " \\u00D4",  " \\u00D5",  " \\u00D6",  " \\u00D7",
    " \\u00D8",  " \\u00D9",  " \\u00DA",  " \\u00DB",  " \\u00DC",  " \\u00DD",  " \\u00DE",  " \\u00DF",
    " \\u00E0",  " \\u00E1",  " \\u00E2",  " \\u00E3",  " \\u00E4",  " \\u00E5",  " \\u00E6",  " \\u00E7",
    " \\u00E8",  " \\u00E9",  " \\u00EA",  " \\u00EB",  " \\u00EC",  " \\u00ED",  " \\u00EE",  " \\u00EF",
    " \\u00F0",  " \\u00F1",  " \\u00F2",  " \\u00F3",  " \\u00F4",  " \\u00F5",  " \\u00F6",  " \\u00F7",
    " \\u00F8",  " \\u00F9",  " \\u00FA",  " \\u00FB",  " \\u00FC",  " \\u00FD",  " \\u00FE",  " \\u00FF"
};

//
// The CARET_ESCAPE_TEXT_MAP mapping array is a slightly modified version of
// the CARET_TEXT_MAP array that uses standard two-character C-style escape
// sequences, when they're defined, to represent control characters (leaving
// 0x1B as "^\\u005B" because '\e' is a non-standard GNU extension). The
// remaining control characters use the caret notation described above.
//

static const char *const CARET_ESCAPE_TEXT_MAP[256] = {
    //
    // Basic Latin Block (ASCII)
    //

         "\\0",  "^\\u0041",  "^\\u0042",  "^\\u0043",  "^\\u0044",  "^\\u0045",  "^\\u0046",       "\\a",
         "\\b",       "\\t",       "\\n",       "\\v",       "\\f",       "\\r",  "^\\u004E",  "^\\u004F",
    "^\\u0050",  "^\\u0051",  "^\\u0052",  "^\\u0053",  "^\\u0054",  "^\\u0055",  "^\\u0056",  "^\\u0057",
    "^\\u0058",  "^\\u0059",  "^\\u005A",  "^\\u005B",  "^\\u005C",  "^\\u005D",  "^\\u005E",  "^\\u005F",

    " \\u0020",  " \\u0021",  " \\u0022",  " \\u0023",  " \\u0024",  " \\u0025",  " \\u0026",  " \\u0027",
    " \\u0028",  " \\u0029",  " \\u002A",  " \\u002B",  " \\u002C",  " \\u002D",  " \\u002E",  " \\u002F",
    " \\u0030",  " \\u0031",  " \\u0032",  " \\u0033",  " \\u0034",  " \\u0035",  " \\u0036",  " \\u0037",
    " \\u0038",  " \\u0039",  " \\u003A",  " \\u003B",  " \\u003C",  " \\u003D",  " \\u003E",  " \\u003F",
    " \\u0040",  " \\u0041",  " \\u0042",  " \\u0043",  " \\u0044",  " \\u0045",  " \\u0046",  " \\u0047",
    " \\u0048",  " \\u0049",  " \\u004A",  " \\u004B",  " \\u004C",  " \\u004D",  " \\u004E",  " \\u004F",
    " \\u0050",  " \\u0051",  " \\u0052",  " \\u0053",  " \\u0054",  " \\u0055",  " \\u0056",  " \\u0057",
    " \\u0058",  " \\u0059",  " \\u005A",  " \\u005B",  " \\u005C",  " \\u005D",  " \\u005E",  " \\u005F",
    " \\u0060",  " \\u0061",  " \\u0062",  " \\u0063",  " \\u0064",  " \\u0065",  " \\u0066",  " \\u0067",
    " \\u0068",  " \\u0069",  " \\u006A",  " \\u006B",  " \\u006C",  " \\u006D",  " \\u006E",  " \\u006F",
    " \\u0070",  " \\u0071",  " \\u0072",  " \\u0073",  " \\u0074",  " \\u0075",  " \\u0076",  " \\u0077",
    " \\u0078",  " \\u0079",  " \\u007A",  " \\u007B",  " \\u007C",  " \\u007D",  " \\u007E",       "\\?",

    //
    // Latin-1 Supplement Block
    //

    "^\\u00C0",  "^\\u00C1",  "^\\u00C2",  "^\\u00C3",  "^\\u00C4",  "^\\u00C5",  "^\\u00C6",  "^\\u00C7",
    "^\\u00C8",  "^\\u00C9",  "^\\u00CA",  "^\\u00CB",  "^\\u00CC",  "^\\u00CD",  "^\\u00CE",  "^\\u00CF",
    "^\\u00D0",  "^\\u00D1",  "^\\u00D2",  "^\\u00D3",  "^\\u00D4",  "^\\u00D5",  "^\\u00D6",  "^\\u00D7",
    "^\\u00D8",  "^\\u00D9",  "^\\u00DA",  "^\\u00DB",  "^\\u00DC",  "^\\u00DD",  "^\\u00DE",  "^\\u00DF",

    " \\u00A0",  " \\u00A1",  " \\u00A2",  " \\u00A3",  " \\u00A4",  " \\u00A5",  " \\u00A6",  " \\u00A7",
    " \\u00A8",  " \\u00A9",  " \\u00AA",  " \\u00AB",  " \\u00AC",  " \\u00AD",  " \\u00AE",  " \\u00AF",
    " \\u00B0",  " \\u00B1",  " \\u00B2",  " \\u00B3",  " \\u00B4",  " \\u00B5",  " \\u00B6",  " \\u00B7",
    " \\u00B8",  " \\u00B9",  " \\u00BA",  " \\u00BB",  " \\u00BC",  " \\u00BD",  " \\u00BE",  " \\u00BF",
    " \\u00C0",  " \\u00C1",  " \\u00C2",  " \\u00C3",  " \\u00C4",  " \\u00C5",  " \\u00C6",  " \\u00C7",
    " \\u00C8",  " \\u00C9",  " \\u00CA",  " \\u00CB",  " \\u00CC",  " \\u00CD",  " \\u00CE",  " \\u00CF",
    " \\u00D0",  " \\u00D1",  " \\u00D2",  " \\u00D3",  " \\u00D4",  " \\u00D5",  " \\u00D6",  " \\u00D7",
    " \\u00D8",  " \\u00D9",  " \\u00DA",  " \\u00DB",  " \\u00DC",  " \\u00DD",  " \\u00DE",  " \\u00DF",
    " \\u00E0",  " \\u00E1",  " \\u00E2",  " \\u00E3",  " \\u00E4",  " \\u00E5",  " \\u00E6",  " \\u00E7",
    " \\u00E8",  " \\u00E9",  " \\u00EA",  " \\u00EB",  " \\u00EC",  " \\u00ED",  " \\u00EE",  " \\u00EF",
    " \\u00F0",  " \\u00F1",  " \\u00F2",  " \\u00F3",  " \\u00F4",  " \\u00F5",  " \\u00F6",  " \\u00F7",
    " \\u00F8",  " \\u00F9",  " \\u00FA",  " \\u00FB",  " \\u00FC",  " \\u00FD",  " \\u00FE",  " \\u00FF"
};

//
// Just like ByteDump.java, all five BYTE field mapping arrays are precomputed
// at compile time rather than generated at runtime with snprintf().
//

static const char *const BINARY_BYTE_MAP[256] = {
    "00000000", "00000001", "00000010", "00000011", "00000100", "00000101", "00000110", "00000111",
    "00001000", "00001001", "00001010", "00001011", "00001100", "00001101", "00001110", "00001111",
    "00010000", "00010001", "00010010", "00010011", "00010100", "00010101", "00010110", "00010111",
    "00011000", "00011001", "00011010", "00011011", "00011100", "00011101", "00011110", "00011111",
    "00100000", "00100001", "00100010", "00100011", "00100100", "00100101", "00100110", "00100111",
    "00101000", "00101001", "00101010", "00101011", "00101100", "00101101", "00101110", "00101111",
    "00110000", "00110001", "00110010", "00110011", "00110100", "00110101", "00110110", "00110111",
    "00111000", "00111001", "00111010", "00111011", "00111100", "00111101", "00111110", "00111111",
    "01000000", "01000001", "01000010", "01000011", "01000100", "01000101", "01000110", "01000111",
    "01001000", "01001001", "01001010", "01001011", "01001100", "01001101", "01001110", "01001111",
    "01010000", "01010001", "01010010", "01010011", "01010100", "01010101", "01010110", "01010111",
    "01011000", "01011001", "01011010", "01011011", "01011100", "01011101", "01011110", "01011111",
    "01100000", "01100001", "01100010", "01100011", "01100100", "01100101", "01100110", "01100111",
    "01101000", "01101001", "01101010", "01101011", "01101100", "01101101", "01101110", "01101111",
    "01110000", "01110001", "01110010", "01110011", "01110100", "01110101", "01110110", "01110111",
    "01111000", "01111001", "01111010", "01111011", "01111100", "01111101", "01111110", "01111111",
    "10000000", "10000001", "10000010", "10000011", "10000100", "10000101", "10000110", "10000111",
    "10001000", "10001001", "10001010", "10001011", "10001100", "10001101", "10001110", "10001111",
    "10010000", "10010001", "10010010", "10010011", "10010100", "10010101", "10010110", "10010111",
    "10011000", "10011001", "10011010", "10011011", "10011100", "10011101", "10011110", "10011111",
    "10100000", "10100001", "10100010", "10100011", "10100100", "10100101", "10100110", "10100111",
    "10101000", "10101001", "10101010", "10101011", "10101100", "10101101", "10101110", "10101111",
    "10110000", "10110001", "10110010", "10110011", "10110100", "10110101", "10110110", "10110111",
    "10111000", "10111001", "10111010", "10111011", "10111100", "10111101", "10111110", "10111111",
    "11000000", "11000001", "11000010", "11000011", "11000100", "11000101", "11000110", "11000111",
    "11001000", "11001001", "11001010", "11001011", "11001100", "11001101", "11001110", "11001111",
    "11010000", "11010001", "11010010", "11010011", "11010100", "11010101", "11010110", "11010111",
    "11011000", "11011001", "11011010", "11011011", "11011100", "11011101", "11011110", "11011111",
    "11100000", "11100001", "11100010", "11100011", "11100100", "11100101", "11100110", "11100111",
    "11101000", "11101001", "11101010", "11101011", "11101100", "11101101", "11101110", "11101111",
    "11110000", "11110001", "11110010", "11110011", "11110100", "11110101", "11110110", "11110111",
    "11111000", "11111001", "11111010", "11111011", "11111100", "11111101", "11111110", "11111111"
};

static const char *const OCTAL_BYTE_MAP[256] = {
    "000", "001", "002", "003", "004", "005", "006", "007", "010", "011", "012", "013", "014", "015", "016", "017",
    "020", "021", "022", "023", "024", "025", "026", "027", "030", "031", "032", "033", "034", "035", "036", "037",
    "040", "041", "042", "043", "044", "045", "046", "047", "050", "051", "052", "053", "054", "055", "056", "057",
    "060", "061", "062", "063", "064", "065", "066", "067", "070", "071", "072", "073", "074", "075", "076", "077",
    "100", "101", "102", "103", "104", "105", "106", "107", "110", "111", "112", "113", "114", "115", "116", "117",
    "120", "121", "122", "123", "124", "125", "126", "127", "130", "131", "132", "133", "134", "135", "136", "137",
    "140", "141", "142", "143", "144", "145", "146", "147", "150", "151", "152", "153", "154", "155", "156", "157",
    "160", "161", "162", "163", "164", "165", "166", "167", "170", "171", "172", "173", "174", "175", "176", "177",
    "200", "201", "202", "203", "204", "205", "206", "207", "210", "211", "212", "213", "214", "215", "216", "217",
    "220", "221", "222", "223", "224", "225", "226", "227", "230", "231", "232", "233", "234", "235", "236", "237",
    "240", "241", "242", "243", "244", "245", "246", "247", "250", "251", "252", "253", "254", "255", "256", "257",
    "260", "261", "262", "263", "264", "265", "266", "267", "270", "271", "272", "273", "274", "275", "276", "277",
    "300", "301", "302", "303", "304", "305", "306", "307", "310", "311", "312", "313", "314", "315", "316", "317",
    "320", "321", "322", "323", "324", "325", "326", "327", "330", "331", "332", "333", "334", "335", "336", "337",
    "340", "341", "342", "343", "344", "345", "346", "347", "350", "351", "352", "353", "354", "355", "356", "357",
    "360", "361", "362", "363", "364", "365", "366", "367", "370", "371", "372", "373", "374", "375", "376", "377"
};

static const char *const DECIMAL_BYTE_MAP[256] = {
    "  0", "  1", "  2", "  3", "  4", "  5", "  6", "  7", "  8", "  9", " 10", " 11", " 12", " 13", " 14", " 15",
    " 16", " 17", " 18", " 19", " 20", " 21", " 22", " 23", " 24", " 25", " 26", " 27", " 28", " 29", " 30", " 31",
    " 32", " 33", " 34", " 35", " 36", " 37", " 38", " 39", " 40", " 41", " 42", " 43", " 44", " 45", " 46", " 47",
    " 48", " 49", " 50", " 51", " 52", " 53", " 54", " 55", " 56", " 57", " 58", " 59", " 60", " 61", " 62", " 63",
    " 64", " 65", " 66", " 67", " 68", " 69", " 70", " 71", " 72", " 73", " 74", " 75", " 76", " 77", " 78", " 79",
    " 80", " 81", " 82", " 83", " 84", " 85", " 86", " 87", " 88", " 89", " 90", " 91", " 92", " 93", " 94", " 95",
    " 96", " 97", " 98", " 99", "100", "101", "102", "103", "104", "105", "106", "107", "108", "109", "110", "111",
    "112", "113", "114", "115", "116", "117", "118", "119", "120", "121", "122", "123", "124", "125", "126", "127",
    "128", "129", "130", "131", "132", "133", "134", "135", "136", "137", "138", "139", "140", "141", "142", "143",
    "144", "145", "146", "147", "148", "149", "150", "151", "152", "153", "154", "155", "156", "157", "158", "159",
    "160", "161", "162", "163", "164", "165", "166", "167", "168", "169", "170", "171", "172", "173", "174", "175",
    "176", "177", "178", "179", "180", "181", "182", "183", "184", "185", "186", "187", "188", "189", "190", "191",
    "192", "193", "194", "195", "196", "197", "198", "199", "200", "201", "202", "203", "204", "205", "206", "207",
    "208", "209", "210", "211", "212", "213", "214", "215", "216", "217", "218", "219", "220", "221", "222", "223",
    "224", "225", "226", "227", "228", "229", "230", "231", "232", "233", "234", "235", "236", "237", "238", "239",
    "240", "241", "242", "243", "244", "245", "246", "247", "248", "249", "250", "251", "252", "253", "254", "255"
};

static const char *const HEX_LOWER_BYTE_MAP[256] = {
    "00", "01", "02", "03", "04", "05", "06", "07", "08", "09", "0a", "0b", "0c", "0d", "0e", "0f",
    "10", "11", "12", "13", "14", "15", "16", "17", "18", "19", "1a", "1b", "1c", "1d", "1e", "1f",
    "20", "21", "22", "23", "24", "25", "26", "27", "28", "29", "2a", "2b", "2c", "2d", "2e", "2f",
    "30", "31", "32", "33", "34", "35", "36", "37", "38", "39", "3a", "3b", "3c", "3d", "3e", "3f",
    "40", "41", "42", "43", "44", "45", "46", "47", "48", "49", "4a", "4b", "4c", "4d", "4e", "4f",
    "50", "51", "52", "53", "54", "55", "56", "57", "58", "59", "5a", "5b", "5c", "5d", "5e", "5f",
    "60", "61", "62", "63", "64", "65", "66", "67", "68", "69", "6a", "6b", "6c", "6d", "6e", "6f",
    "70", "71", "72", "73", "74", "75", "76", "77", "78", "79", "7a", "7b", "7c", "7d", "7e", "7f",
    "80", "81", "82", "83", "84", "85", "86", "87", "88", "89", "8a", "8b", "8c", "8d", "8e", "8f",
    "90", "91", "92", "93", "94", "95", "96", "97", "98", "99", "9a", "9b", "9c", "9d", "9e", "9f",
    "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "aa", "ab", "ac", "ad", "ae", "af",
    "b0", "b1", "b2", "b3", "b4", "b5", "b6", "b7", "b8", "b9", "ba", "bb", "bc", "bd", "be", "bf",
    "c0", "c1", "c2", "c3", "c4", "c5", "c6", "c7", "c8", "c9", "ca", "cb", "cc", "cd", "ce", "cf",
    "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "d8", "d9", "da", "db", "dc", "dd", "de", "df",
    "e0", "e1", "e2", "e3", "e4", "e5", "e6", "e7", "e8", "e9", "ea", "eb", "ec", "ed", "ee", "ef",
    "f0", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "fa", "fb", "fc", "fd", "fe", "ff"
};

static const char *const HEX_UPPER_BYTE_MAP[256] = {
    "00", "01", "02", "03", "04", "05", "06", "07", "08", "09", "0A", "0B", "0C", "0D", "0E", "0F",
    "10", "11", "12", "13", "14", "15", "16", "17", "18", "19", "1A", "1B", "1C", "1D", "1E", "1F",
    "20", "21", "22", "23", "24", "25", "26", "27", "28", "29", "2A", "2B", "2C", "2D", "2E", "2F",
    "30", "31", "32", "33", "34", "35", "36", "37", "38", "39", "3A", "3B", "3C", "3D", "3E", "3F",
    "40", "41", "42", "43", "44", "45", "46", "47", "48", "49", "4A", "4B", "4C", "4D", "4E", "4F",
    "50", "51", "52", "53", "54", "55", "56", "57", "58", "59", "5A", "5B", "5C", "5D", "5E", "5F",
    "60", "61", "62", "63", "64", "65", "66", "67", "68", "69", "6A", "6B", "6C", "6D", "6E", "6F",
    "70", "71", "72", "73", "74", "75", "76", "77", "78", "79", "7A", "7B", "7C", "7D", "7E", "7F",
    "80", "81", "82", "83", "84", "85", "86", "87", "88", "89", "8A", "8B", "8C", "8D", "8E", "8F",
    "90", "91", "92", "93", "94", "95", "96", "97", "98", "99", "9A", "9B", "9C", "9D", "9E", "9F",
    "A0", "A1", "A2", "A3", "A4", "A5", "A6", "A7", "A8", "A9", "AA", "AB", "AC", "AD", "AE", "AF",
    "B0", "B1", "B2", "B3", "B4", "B5", "B6", "B7", "B8", "B9", "BA", "BB", "BC", "BD", "BE", "BF",
    "C0", "C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "CA", "CB", "CC", "CD", "CE", "CF",
    "D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7", "D8", "D9", "DA", "DB", "DC", "DD", "DE", "DF",
    "E0", "E1", "E2", "E3", "E4", "E5", "E6", "E7", "E8", "E9", "EA", "EB", "EC", "ED", "EE", "EF",
    "F0", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "FA", "FB", "FC", "FD", "FE", "FF"
};

//
// Active mutable copies of the selected BYTE and TEXT field mapping arrays,
// allocated during initialize4_maps() and optionally wrapped with ANSI color
// escape sequences during initialize5_attributes(), along with precomputed
// entry byte lengths so the dump loops can copy entries via memcpy() without
// per-byte strlen() calls.
//

static char **byte_map = NULL;
static char **text_map = NULL;
static size_t byte_map_len[256];
static size_t text_map_len[256];
static size_t max_byte_entry_len = 0;
static size_t max_text_entry_len = 0;

//
// Fast address formatting state initialized by initialize4_maps() and used by
// dump_formatted_address() as a faster alternative to calling snprintf() on
// every record. Passing --debug=addresses leaves addr_map NULL so snprintf()
// is forced for benchmarking.
//

static const char *addr_map = NULL;
static char *addr_buffer = NULL;
static size_t addr_buffer_length = 0;

//
// ANSI escape sequences used in initialize5_attributes() to selectively change
// foreground and background attributes of strings in byte_map and text_map.
//
// NOTE - the reset entries ("FOREGROUND.reset" and "BACKGROUND.reset") map to
// empty strings rather than "\x1B[39m" or "\x1B[49m" so selecting "reset" on a
// byte cancels any previously assigned color without emitting escape overhead.
//

static const StringEntry ANSI_ESCAPE[] = {
    //
    // Foreground color escape sequences.
    //

    { "FOREGROUND.black", "\x1B[30m" },
    { "FOREGROUND.red", "\x1B[31m" },
    { "FOREGROUND.green", "\x1B[32m" },
    { "FOREGROUND.yellow", "\x1B[33m" },
    { "FOREGROUND.blue", "\x1B[34m" },
    { "FOREGROUND.magenta", "\x1B[35m" },
    { "FOREGROUND.cyan", "\x1B[36m" },
    { "FOREGROUND.white", "\x1B[37m" },

    { "FOREGROUND.alt-black", "\x1B[90m" },
    { "FOREGROUND.alt-red", "\x1B[91m" },
    { "FOREGROUND.alt-green", "\x1B[92m" },
    { "FOREGROUND.alt-yellow", "\x1B[93m" },
    { "FOREGROUND.alt-blue", "\x1B[94m" },
    { "FOREGROUND.alt-magenta", "\x1B[95m" },
    { "FOREGROUND.alt-cyan", "\x1B[96m" },
    { "FOREGROUND.alt-white", "\x1B[97m" },

    { "FOREGROUND.bright-black", "\x1B[1;30m" },
    { "FOREGROUND.bright-red", "\x1B[1;31m" },
    { "FOREGROUND.bright-green", "\x1B[1;32m" },
    { "FOREGROUND.bright-yellow", "\x1B[1;33m" },
    { "FOREGROUND.bright-blue", "\x1B[1;34m" },
    { "FOREGROUND.bright-magenta", "\x1B[1;35m" },
    { "FOREGROUND.bright-cyan", "\x1B[1;36m" },
    { "FOREGROUND.bright-white", "\x1B[1;37m" },

    //
    // Blinking foreground color escape sequences.
    //

    { "FOREGROUND.blink-black", "\x1B[5;30m" },
    { "FOREGROUND.blink-red", "\x1B[5;31m" },
    { "FOREGROUND.blink-green", "\x1B[5;32m" },
    { "FOREGROUND.blink-yellow", "\x1B[5;33m" },
    { "FOREGROUND.blink-blue", "\x1B[5;34m" },
    { "FOREGROUND.blink-magenta", "\x1B[5;35m" },
    { "FOREGROUND.blink-cyan", "\x1B[5;36m" },
    { "FOREGROUND.blink-white", "\x1B[5;37m" },

    { "FOREGROUND.blink-alt-black", "\x1B[5;90m" },
    { "FOREGROUND.blink-alt-red", "\x1B[5;91m" },
    { "FOREGROUND.blink-alt-green", "\x1B[5;92m" },
    { "FOREGROUND.blink-alt-yellow", "\x1B[5;93m" },
    { "FOREGROUND.blink-alt-blue", "\x1B[5;94m" },
    { "FOREGROUND.blink-alt-magenta", "\x1B[5;95m" },
    { "FOREGROUND.blink-alt-cyan", "\x1B[5;96m" },
    { "FOREGROUND.blink-alt-white", "\x1B[5;97m" },

    { "FOREGROUND.blink-bright-black", "\x1B[5;1;30m" },
    { "FOREGROUND.blink-bright-red", "\x1B[5;1;31m" },
    { "FOREGROUND.blink-bright-green", "\x1B[5;1;32m" },
    { "FOREGROUND.blink-bright-yellow", "\x1B[5;1;33m" },
    { "FOREGROUND.blink-bright-blue", "\x1B[5;1;34m" },
    { "FOREGROUND.blink-bright-magenta", "\x1B[5;1;35m" },
    { "FOREGROUND.blink-bright-cyan", "\x1B[5;1;36m" },
    { "FOREGROUND.blink-bright-white", "\x1B[5;1;37m" },

    { "FOREGROUND.reset", "" },

    //
    // Background color escape sequences - background blinking isn't possible.
    //

    { "BACKGROUND.black", "\x1B[40m" },
    { "BACKGROUND.red", "\x1B[41m" },
    { "BACKGROUND.green", "\x1B[42m" },
    { "BACKGROUND.yellow", "\x1B[43m" },
    { "BACKGROUND.blue", "\x1B[44m" },
    { "BACKGROUND.magenta", "\x1B[45m" },
    { "BACKGROUND.cyan", "\x1B[46m" },
    { "BACKGROUND.white", "\x1B[47m" },

    { "BACKGROUND.alt-black", "\x1B[100m" },
    { "BACKGROUND.alt-red", "\x1B[101m" },
    { "BACKGROUND.alt-green", "\x1B[102m" },
    { "BACKGROUND.alt-yellow", "\x1B[103m" },
    { "BACKGROUND.alt-blue", "\x1B[104m" },
    { "BACKGROUND.alt-magenta", "\x1B[105m" },
    { "BACKGROUND.alt-cyan", "\x1B[106m" },
    { "BACKGROUND.alt-white", "\x1B[107m" },

    { "BACKGROUND.bright-black", "\x1B[1;40m" },
    { "BACKGROUND.bright-red", "\x1B[1;41m" },
    { "BACKGROUND.bright-green", "\x1B[1;42m" },
    { "BACKGROUND.bright-yellow", "\x1B[1;43m" },
    { "BACKGROUND.bright-blue", "\x1B[1;44m" },
    { "BACKGROUND.bright-magenta", "\x1B[1;45m" },
    { "BACKGROUND.bright-cyan", "\x1B[1;46m" },
    { "BACKGROUND.bright-white", "\x1B[1;47m" },

    { "BACKGROUND.reset", "" },

    //
    // Reset all escape sequences.
    //

    { "RESET.attributes", "\x1B[0m" }
};

static const char *const ATTRIBUTE_TABLE_KEYS[] = {
    "BYTE_BACKGROUND",
    "BYTE_FOREGROUND",
    "TEXT_BACKGROUND",
    "TEXT_FOREGROUND"
};

static const char *const DEFAULT_DEBUG_MODES[] = {
    "foreground",
    "background",
    "bytemap",
    "textmap",
    "settings"
};

static AttributeTables attribute_tables;
static int arguments_consumed = 0;

//
// Top-level command line option identifiers and keyword table used by
// lookup_keyword() so options() can dispatch via a C switch statement that
// mirrors the switch/case structure in Bash, Java, and Python.
//

typedef enum {
    OPT_UNKNOWN = 0,
    OPT_ADDR,
    OPT_ADDR_PREFIX,
    OPT_ADDR_SUFFIX,
    OPT_BACKGROUND,
    OPT_BYTE,
    OPT_BYTE_BACKGROUND,
    OPT_BYTE_FOREGROUND,
    OPT_BYTE_PREFIX,
    OPT_BYTE_SEPARATOR,
    OPT_BYTE_SUFFIX,
    OPT_COPYRIGHT,
    OPT_DEBUG,
    OPT_END_OPTIONS,
    OPT_FOREGROUND,
    OPT_HELP,
    OPT_LENGTH,
    OPT_LENGTH_LIMIT,
    OPT_LICENSE,
    OPT_NARROW,
    OPT_READ,
    OPT_SPACING,
    OPT_START,
    OPT_STDIN,
    OPT_TEXT,
    OPT_TEXT_BACKGROUND,
    OPT_TEXT_FOREGROUND,
    OPT_TEXT_PREFIX,
    OPT_TEXT_SUFFIX,
    OPT_VERSION,
    OPT_WIDE
} OptionId;

static const KeywordEntry OPTION_KEYWORDS[] = {
    { "--addr=", OPT_ADDR },
    { "--addr-prefix=", OPT_ADDR_PREFIX },
    { "--addr-suffix=", OPT_ADDR_SUFFIX },
    { "--background=", OPT_BACKGROUND },
    { "--byte=", OPT_BYTE },
    { "--byte-background=", OPT_BYTE_BACKGROUND },
    { "--byte-foreground=", OPT_BYTE_FOREGROUND },
    { "--byte-prefix=", OPT_BYTE_PREFIX },
    { "--byte-separator=", OPT_BYTE_SEPARATOR },
    { "--byte-suffix=", OPT_BYTE_SUFFIX },
    { "--copyright", OPT_COPYRIGHT },
    { "--debug=", OPT_DEBUG },
    { "--foreground=", OPT_FOREGROUND },
    { "--help", OPT_HELP },
    { "-?", OPT_HELP },
    { "--length=", OPT_LENGTH },
    { "--length-limit=", OPT_LENGTH_LIMIT },
    { "--license", OPT_LICENSE },
    { "--narrow", OPT_NARROW },
    { "--read=", OPT_READ },
    { "--spacing=", OPT_SPACING },
    { "--start=", OPT_START },
    { "--text=", OPT_TEXT },
    { "--text-background=", OPT_TEXT_BACKGROUND },
    { "--text-foreground=", OPT_TEXT_FOREGROUND },
    { "--text-prefix=", OPT_TEXT_PREFIX },
    { "--text-suffix=", OPT_TEXT_SUFFIX },
    { "--version", OPT_VERSION },
    { "--wide", OPT_WIDE },
    { "-", OPT_STDIN },
    { "--", OPT_END_OPTIONS }
};

///////////////////////////////////
//
// Function Declarations
//
///////////////////////////////////

static void
arguments(int argc, char **argv);

static void
byte_selector(const char *attribute, const char *tokens, char **output);

static void
debug(size_t count, const char *const *modes);

static void
dump(FILE *input, FILE *output);

static void
dump_all(FILE *input, FILE *output);

static void
dump_all_single_record(FILE *input, FILE *output);

static void
dump_byte_field(FILE *input, FILE *output);

static size_t
dump_formatted_address(int64_t address, char *dest);

static void
dump_text_field(FILE *input, FILE *output);

static void
help(void);

static void
initialize(void);

static void
initialize1_fields(void);

static void
initialize2_field_widths(void);

static void
initialize3_layout(void);

static void
initialize4_maps(void);

static void
initialize5_attributes(void);

static void
options(int argc, char **argv);

static void
setup(int argc, char **argv);

///////////////////////////////////
//
// ByteDump Functions
//
///////////////////////////////////

static void
arguments(int argc, char **argv) {

    FILE *input;
    const char *arg;

    //
    // Expects at most one argument, which must be "-" or the name of a readable
    // file that's not a directory. Standard input is read when there aren't any
    // arguments or when "-" is the only argument. A representation of the bytes
    // in the input file is written to standard output in a style controlled by
    // the command line options.
    //
    // Treating "-" as an abbreviation for standard input, before checking to
    // see if it's the name of a readable file or directory in the current
    // directory, matches the way Linux commands typically handle it. A pathname
    // containing at least one "/" (e.g., ./-) is how to reference a file named
    // "-" on the command line.
    //

    if (argc <= 1) {
        arg = (argc > 0) ? argv[0] : "-";
        if (strcmp(arg, "-") == 0 || path_is_readable(arg)) {
            if (strcmp(arg, "-") == 0 || !path_is_directory(arg)) {
                if (strcmp(arg, "-") != 0) {
                    input = fopen(arg, "rb");
                    if (input != NULL) {
                        dump(input, stdout);
                        fclose(input);
                    } else {
                        user_error("problem opening input file %s", arg);
                    }
                } else {
                    dump(stdin, stdout);
                }
            } else {
                user_error("argument %s is a directory", delimit(arg));
            }
        } else {
            user_error("argument %s isn't a readable file", delimit(arg));
        }
    } else {
        user_error("too many non-option command line arguments: %s", delimit_args(argc, argv));
    }
}


static void
byte_selector(const char *attribute, const char *tokens, char **output) {

    RegexManager manager;
    StringBuffer joined_chars;
    uint32_t *codepoints;
    const char *after_prefix;
    const char *group2;
    const char *group4;
    const char *prefix_group;
    const char *sep;
    char *current_tokens;
    char *hex_token;
    char *name;
    char *next_tokens;
    char *raw_pattern;
    char *raw_prefix;
    char *raw_suffix;
    char *recursive_selector;
    char *tail;
    char *tokens_start;
    bool *seen;
    size_t body_length;
    size_t code_count;
    size_t code_index;
    size_t matched_length;
    uint32_t code;
    int base;
    int count;
    int first;
    int index;
    int last;

    //
    // Called to parse a string that's supposed to assign an attribute
    // (primarily a color) to a group of bytes whenever any of them is displayed
    // in the BYTE or TEXT fields of the dump that this program produces.
    // Simple recursion is used to implement character classes and raw strings,
    // while the initial call is always triggered by a command line option.
    //
    // The first argument identifies the attribute that the user wants applied
    // to the bytes selected by the second argument. This function figures out
    // the numeric values of the selected bytes and stores the attribute at each
    // selected byte's index in the 256-element table passed as output.
    //
    // The second argument is the byte selector and is parsed using regular
    // expressions. The selector consists of space-separated tokens representing
    // integers, integer ranges, character classes, and a modified form of Rust
    // raw string literals.
    //
    // A selector string that starts with an optional base prefix and is
    // followed by tokens completely enclosed in a single pair of parentheses
    // picks the base used to evaluate all numbers in the selector: "0x" or
    // "0X" selects hex, "0" selects octal, and no prefix (just parentheses)
    // selects decimal.
    //
    // If a base is set, every character in an integer token must be a valid
    // digit in that base. Otherwise C-style literal syntax applies ("0x"/"0X"
    // for hex, leading "0" for octal, nonzero leading digit for decimal). An
    // integer range is a pair of integers in the same base separated by '-'
    // representing a closed interval. Any integer or portion of a range that
    // doesn't fit in a byte [0, 255] is ignored.
    //
    // A character class uses a short lowercase name bracketed by "[:" and ":]"
    // to select one of the 12 standard POSIX classes or 3 custom contiguous
    // byte blocks:
    //
    //     [:alnum:]      [:digit:]      [:punct:]
    //     [:alpha:]      [:graph:]      [:space:]
    //     [:blank:]      [:lower:]      [:upper:]
    //     [:cntrl:]      [:print:]      [:xdigit:]
    //
    //     [:ascii:]      [:latin1:]     [:all:]
    //
    // A modified Rust raw string literal starts with 'r', zero or more '#'
    // characters, and a single or double quote, and ends with the matching
    // quote followed by the same number of '#' characters:
    //
    //       r"hello, world"
    //       r'hello, world'
    //      r#'hello, world'#
    //     r##"hello, world"##
    //
    // Characters inside the raw string are decoded in the user's locale to
    // their Unicode code points, and code points less than 256 select the
    // corresponding byte values.
    //

    regex_init(&manager);
    current_tokens = xstrdup((tokens != NULL) ? tokens : "");
    base = 0;

    //
    // First check for the optional base prefix.
    //

    if (regex_matched(&manager, current_tokens, "^[ \\t]*(0[xX]?)?[(](.*)[)][ \\t]*$")) {
        prefix_group = regex_group(&manager, 1);
        next_tokens = xstrdup(regex_group(&manager, 2));

        if (prefix_group == NULL) {
            base = 10;
        } else if (strcmp(prefix_group, "0x") == 0 || strcmp(prefix_group, "0X") == 0) {
            base = 16;
        } else if (strcmp(prefix_group, "0") == 0) {
            base = 8;
        } else {
            internal_error("selector base prefix %s has not been implemented", delimit(prefix_group));
        }

        free(current_tokens);
        current_tokens = next_tokens;
    }

    while (regex_matched(&manager, current_tokens, "^[ \\t]*([^ \\t].*)")) {
        next_tokens = xstrdup(regex_group(&manager, 1));
        free(current_tokens);
        current_tokens = next_tokens;
        tokens_start = xstrdup(current_tokens);

        if (regex_matched(&manager, current_tokens, "^(0[xX]?)?[0-9a-fA-F]")) {
            first = 0;
            last = -1;
            if (base > 0) {
                if (base == 16) {
                    if (regex_matched(&manager, current_tokens, "^(([0-9a-fA-F]+)([-]([0-9a-fA-F]+))?)([ \\t]+|$)")) {
                        group2 = regex_group(&manager, 2);
                        group4 = regex_group(&manager, 4);
                        first = parse_selector_int(group2, 16);
                        last = (group4 != NULL) ? parse_selector_int(group4, 16) : first;
                        matched_length = strlen(regex_group(&manager, 0));
                        next_tokens = xstrdup(current_tokens + matched_length);
                        free(current_tokens);
                        current_tokens = next_tokens;
                    } else {
                        user_error("problem extracting a hex integer from %s", delimit(tokens_start));
                    }
                } else if (base == 8) {
                    if (regex_matched(&manager, current_tokens, "^(([0-7]+)([-]([0-7]+))?)([ \\t]+|$)")) {
                        group2 = regex_group(&manager, 2);
                        group4 = regex_group(&manager, 4);
                        first = parse_selector_int(group2, 8);
                        last = (group4 != NULL) ? parse_selector_int(group4, 8) : first;
                        matched_length = strlen(regex_group(&manager, 0));
                        next_tokens = xstrdup(current_tokens + matched_length);
                        free(current_tokens);
                        current_tokens = next_tokens;
                    } else {
                        user_error("problem extracting an octal integer from %s", delimit(tokens_start));
                    }
                } else if (base == 10) {
                    if (regex_matched(&manager, current_tokens, "^(([1-9][0-9]*)([-]([1-9][0-9]*))?)([ \\t]+|$)")) {
                        group2 = regex_group(&manager, 2);
                        group4 = regex_group(&manager, 4);
                        first = parse_selector_int(group2, 10);
                        last = (group4 != NULL) ? parse_selector_int(group4, 10) : first;
                        matched_length = strlen(regex_group(&manager, 0));
                        next_tokens = xstrdup(current_tokens + matched_length);
                        free(current_tokens);
                        current_tokens = next_tokens;
                    } else {
                        user_error("problem extracting a decimal integer from %s", delimit(tokens_start));
                    }
                } else {
                    internal_error("base %s has not been implemented", delimit_int(base));
                }
            } else {
                if (regex_matched(&manager, current_tokens, "^(0[xX]([0-9a-fA-F]+)([-]0[xX]([0-9a-fA-F]+))?)([ \\t]+|$)")) {
                    group2 = regex_group(&manager, 2);
                    group4 = regex_group(&manager, 4);
                    first = parse_selector_int(group2, 16);
                    last = (group4 != NULL) ? parse_selector_int(group4, 16) : first;
                    matched_length = strlen(regex_group(&manager, 0));
                    next_tokens = xstrdup(current_tokens + matched_length);
                    free(current_tokens);
                    current_tokens = next_tokens;
                } else if (regex_matched(&manager, current_tokens, "^((0[0-7]*)([-](0[0-7]*))?)([ \\t]+|$)")) {
                    group2 = regex_group(&manager, 2);
                    group4 = regex_group(&manager, 4);
                    first = parse_selector_int(group2, 8);
                    last = (group4 != NULL) ? parse_selector_int(group4, 8) : first;
                    matched_length = strlen(regex_group(&manager, 0));
                    next_tokens = xstrdup(current_tokens + matched_length);
                    free(current_tokens);
                    current_tokens = next_tokens;
                } else if (regex_matched(&manager, current_tokens, "^(([1-9][0-9]*)([-]([1-9][0-9]*))?)([ \\t]+|$)")) {
                    group2 = regex_group(&manager, 2);
                    group4 = regex_group(&manager, 4);
                    first = parse_selector_int(group2, 10);
                    last = (group4 != NULL) ? parse_selector_int(group4, 10) : first;
                    matched_length = strlen(regex_group(&manager, 0));
                    next_tokens = xstrdup(current_tokens + matched_length);
                    free(current_tokens);
                    current_tokens = next_tokens;
                } else {
                    user_error("problem extracting an integer from %s", delimit(tokens_start));
                }
            }

            if (first <= last && first < 256) {
                if (last > 255) {
                    last = 255;
                }
                for (index = first; index <= last; index++) {
                    attribute_tables_set(output, index, attribute);
                }
            }
        } else if (regex_matched(&manager, current_tokens, "^\\[:")) {
            if (regex_matched(&manager, current_tokens, "^\\[:([a-zA-Z0-9]+):\\]([ \\t]+|$)")) {
                name = xstrdup(regex_group(&manager, 1));
                matched_length = strlen(regex_group(&manager, 0));
                next_tokens = xstrdup(current_tokens + matched_length);
                free(current_tokens);
                current_tokens = next_tokens;

                //
                // POSIX and custom character class names - these hex mappings
                // were generated by debugging code in ByteDump.java so all
                // bytedump implementations select identical byte sets.
                //

                if (strcmp(name, "alnum") == 0) {
                    byte_selector(attribute, "0x(30-39 41-5A 61-7A AA B5 BA C0-D6 D8-F6 F8-FF)", output);
                } else if (strcmp(name, "alpha") == 0) {
                    byte_selector(attribute, "0x(41-5A 61-7A AA B5 BA C0-D6 D8-F6 F8-FF)", output);
                } else if (strcmp(name, "blank") == 0) {
                    byte_selector(attribute, "0x(09 20 A0)", output);
                } else if (strcmp(name, "cntrl") == 0) {
                    byte_selector(attribute, "0x(00-1F 7F-9F)", output);
                } else if (strcmp(name, "digit") == 0) {
                    byte_selector(attribute, "0x(30-39)", output);
                } else if (strcmp(name, "graph") == 0) {
                    byte_selector(attribute, "0x(21-7E A1-FF)", output);
                } else if (strcmp(name, "lower") == 0) {
                    byte_selector(attribute, "0x(61-7A AA B5 BA DF-F6 F8-FF)", output);
                } else if (strcmp(name, "print") == 0) {
                    byte_selector(attribute, "0x(20-7E A0-FF)", output);
                } else if (strcmp(name, "punct") == 0) {
                    byte_selector(attribute, "0x(21-23 25-2A 2C-2F 3A-3B 3F-40 5B-5D 5F 7B 7D A1 A7 AB B6-B7 BB BF)", output);
                } else if (strcmp(name, "space") == 0) {
                    byte_selector(attribute, "0x(09-0D 20 85 A0)", output);
                } else if (strcmp(name, "upper") == 0) {
                    byte_selector(attribute, "0x(41-5A C0-D6 D8-DE)", output);
                } else if (strcmp(name, "xdigit") == 0) {
                    byte_selector(attribute, "0x(30-39 41-46 61-66)", output);
                } else if (strcmp(name, "ascii") == 0) {
                    byte_selector(attribute, "0x(00-7F)", output);
                } else if (strcmp(name, "latin1") == 0) {
                    byte_selector(attribute, "0x(80-FF)", output);
                } else if (strcmp(name, "all") == 0) {
                    byte_selector(attribute, "0x(00-FF)", output);
                } else {
                    user_error("%s is not the name of an implemented character class", delimit(name));
                }
                free(name);
            } else {
                user_error("problem extracting a character class from %s", delimit(tokens_start));
            }
        } else if (regex_matched(&manager, current_tokens, "^(r([#]*)(\"|'))")) {
            raw_prefix = xstrdup(regex_group(&manager, 1));
            raw_suffix = xasprintf("%s%s", regex_group(&manager, 3), regex_group(&manager, 2));
            after_prefix = current_tokens + strlen(raw_prefix);
            raw_pattern = xasprintf("%s(.*)", raw_suffix);

            //
            // POSIX ERE finds the earliest starting position where raw_suffix
            // matches in after_prefix, so group 1 captures everything after the
            // first matching closing delimiter even when multiple raw strings
            // appear in the same selector.
            //

            if (regex_matched(&manager, after_prefix, raw_pattern)) {
                tail = xstrdup(regex_group(&manager, 1));
                if (regex_matched(&manager, tail, "^([ \\t]|$)")) {
                    body_length = strlen(after_prefix) - (strlen(raw_suffix) + strlen(tail));
                    seen = xcalloc(256, sizeof(*seen));
                    count = 0;
                    codepoints = NULL;
                    code_count = 0;

                    if (decode_locale_codepoints(after_prefix, body_length, &codepoints, &code_count)) {
                        for (code_index = 0; code_index < code_count; code_index++) {
                            code = codepoints[code_index];
                            if (code < 256U && !seen[code]) {
                                seen[code] = true;
                                count++;
                            }
                        }
                    }
                    free(codepoints);

                    if (count > 0) {
                        sb_init(&joined_chars);
                        sep = "";
                        for (index = 0; index < 256; index++) {
                            if (seen[index]) {
                                hex_token = xasprintf("%s%02X", sep, (unsigned int)index);
                                sb_append(&joined_chars, hex_token);
                                free(hex_token);
                                sep = " ";
                            }
                        }
                        recursive_selector = xasprintf("0x(%s)", joined_chars.data);
                        sb_free(&joined_chars);
                        byte_selector(attribute, recursive_selector, output);
                        free(recursive_selector);
                    }

                    free(seen);
                    free(current_tokens);
                    current_tokens = tail;
                } else {
                    user_error("all tokens must be space separated in byte selector %s", delimit(tokens_start));
                }
            } else {
                user_error("can't find raw string suffix %s in byte selector %s", delimit(raw_suffix), delimit(tokens_start));
            }

            free(raw_pattern);
            free(raw_suffix);
            free(raw_prefix);
        } else {
            user_error("no valid token found at the start of byte selector %s", delimit(tokens_start));
        }

        free(tokens_start);
    }

    free(current_tokens);
    regex_free(&manager);
}


static void
debug(size_t count, const char *const *modes) {

    const char *const *active_modes;
    const char *mode;
    const char *prefix;
    size_t active_count;
    size_t index;
    int col;
    int row;

    //
    // Takes zero or more debugging mode names and emits output to standard
    // error for every enabled mode in a deterministic order independent of how
    // --debug options were ordered on the command line.
    //

    if (count == 0 || modes == NULL) {
        active_modes = DEFAULT_DEBUG_MODES;
        active_count = ARRAY_SIZE(DEFAULT_DEBUG_MODES);
    } else {
        active_modes = modes;
        active_count = count;
    }

    for (index = 0; index < active_count; index++) {
        mode = active_modes[index];
        if (strcmp(mode, "background") == 0) {
            if (DEBUG_background) {
                attribute_tables_dump(&attribute_tables, "BYTE_BACKGROUND", "[Debug] ");
                attribute_tables_dump(&attribute_tables, "TEXT_BACKGROUND", "[Debug] ");
            }
        } else if (strcmp(mode, "bytemap") == 0) {
            if (DEBUG_bytemap && byte_map != NULL) {
                fprintf(stderr, "[Debug] byte_map[256]:\n");
                for (row = 0; row < 16; row++) {
                    prefix = "[Debug]    ";
                    for (col = 0; col < 16; col++) {
                        fprintf(stderr, "%s%s", prefix, byte_map[16 * row + col]);
                        prefix = " ";
                    }
                    fprintf(stderr, "\n");
                }
                fprintf(stderr, "\n");
            }
        } else if (strcmp(mode, "foreground") == 0) {
            if (DEBUG_foreground) {
                attribute_tables_dump(&attribute_tables, "BYTE_FOREGROUND", "[Debug] ");
                attribute_tables_dump(&attribute_tables, "TEXT_FOREGROUND", "[Debug] ");
            }
        } else if (strcmp(mode, "settings") == 0) {
            if (DEBUG_settings) {
                dump_debug_settings(SETTINGS_TABLE, ARRAY_SIZE(SETTINGS_TABLE), DEBUG_settings_prefixes);
            }
        } else if (strcmp(mode, "textmap") == 0) {
            if (DEBUG_textmap && text_map != NULL) {
                fprintf(stderr, "[Debug] text_map[256]:\n");
                for (row = 0; row < 16; row++) {
                    prefix = "[Debug]    ";
                    for (col = 0; col < 16; col++) {
                        fprintf(stderr, "%s%s", prefix, text_map[16 * row + col]);
                        prefix = " ";
                    }
                    fprintf(stderr, "\n");
                }
                fprintf(stderr, "\n");
            }
        }
    }
}


static void
dump(FILE *input, FILE *output) {

    unsigned char *skip_buffer;
    int64_t remaining;
    size_t count;
    size_t request;

    //
    // Positions the input stream at DUMP_input_start (using 64-bit fseeko()
    // when seekable and falling back to chunked reads for pipes and other
    // non-seekable streams) and dispatches to the specialized dump routine
    // matching the active field flags and record length.
    //

    if (DUMP_input_start > 0) {
        if (fseeko(input, (off_t)DUMP_input_start, SEEK_CUR) != 0) {
            clearerr(input);
            skip_buffer = xmalloc((size_t)DUMP_input_maxbuf);
            remaining = DUMP_input_start;
            while (remaining > 0) {
                request = (remaining < (int64_t)DUMP_input_maxbuf)
                    ? (size_t)remaining
                    : (size_t)DUMP_input_maxbuf;
                count = fread(skip_buffer, 1, request, input);
                if (count == 0) {
                    if (ferror(input)) {
                        user_error("problem reading input stream: %s", strerror(errno));
                    }
                    break;
                }
                remaining -= (int64_t)count;
            }
            free(skip_buffer);
        }
    }

    if (DUMP_record_length > 0) {
        if (DUMP_field_flags == BYTE_field_flag) {
            dump_byte_field(input, output);
        } else if (DUMP_field_flags == TEXT_field_flag) {
            dump_text_field(input, output);
        } else {
            dump_all(input, output);
        }
    } else {
        dump_all_single_record(input, output);
    }

    if (ferror(input)) {
        user_error("problem reading input stream: %s", strerror(errno));
    }
    if (fflush(output) != 0 || ferror(output)) {
        user_error("problem writing output stream: %s", strerror(errno));
    }
}


static void
dump_all(FILE *input, FILE *output) {

    char *const *bmap;
    char *const *tmap;
    const size_t *bmap_len;
    const size_t *tmap_len;
    const unsigned char *rec;
    unsigned char *in_buffer;
    const char *addr_prefix;
    const char *byte_separator;
    const char *record_separator;
    const char *text_separator;
    const char *text_suffix;
    char *addr_suffix;
    char *byte_prefix;
    char *byte_suffix;
    char *cursor;
    char *out_buffer;
    char *text_prefix;
    int64_t address;
    int64_t remaining;
    size_t addr_prefix_len;
    size_t addr_suffix_len;
    size_t available;
    size_t byte_prefix_len;
    size_t byte_sep_len;
    size_t byte_suffix_len;
    size_t carry;
    size_t count;
    size_t in_cap;
    size_t index;
    size_t len;
    size_t max_record_bytes;
    size_t offset;
    size_t out_cap;
    size_t out_len;
    size_t pad_bytes;
    size_t pad_width;
    size_t rec_count;
    size_t record_len;
    size_t record_sep_len;
    size_t request;
    size_t space;
    size_t text_prefix_len;
    size_t text_sep_len;
    size_t text_suffix_len;
    unsigned char b;
    char sep_char;
    bool addr_enabled;
    bool byte_enabled;
    bool done_reading;
    bool limit_reads;
    bool text_enabled;

    //
    // Primary fixed-length record dumper. Handles both WIDE and NARROW layouts
    // uniformly because initialize3_layout() folds NARROW newlines, indents,
    // and column-stretching spaces directly into the field prefix and separator
    // strings before dumping begins.
    //
    // NOTE - to avoid per-token stdio locking and strlen() scans across
    // millions of records, input is read in 64 KB chunks (carrying any partial
    // trailing record across slow pipe reads until EOF) and records are
    // assembled directly in out_buffer via memcpy() using precomputed map entry
    // lengths before flushing blocks with fwrite().
    //

    if (DUMP_record_length > 0) {
        addr_prefix = ADDR_prefix;
        addr_suffix = xasprintf("%s%s", ADDR_suffix, ADDR_field_separator);
        byte_prefix = xasprintf("%s%s", BYTE_indent, BYTE_prefix);
        byte_separator = BYTE_separator;
        byte_suffix = xasprintf("%s%s", BYTE_suffix, BYTE_field_separator);
        text_prefix = xasprintf("%s%s", TEXT_indent, TEXT_prefix);
        text_separator = TEXT_separator;
        text_suffix = TEXT_suffix;
        record_separator = DUMP_record_separator;

        addr_prefix_len = strlen(addr_prefix);
        addr_suffix_len = strlen(addr_suffix);
        byte_prefix_len = strlen(byte_prefix);
        byte_sep_len = strlen(byte_separator);
        byte_suffix_len = strlen(byte_suffix);
        text_prefix_len = strlen(text_prefix);
        text_sep_len = strlen(text_separator);
        text_suffix_len = strlen(text_suffix);
        record_sep_len = strlen(record_separator);

        addr_enabled = (ADDR_format != NULL && ADDR_format[0] != '\0');
        byte_enabled = (byte_map != NULL);
        text_enabled = (text_map != NULL);

        bmap = byte_map;
        tmap = text_map;
        bmap_len = byte_map_len;
        tmap_len = text_map_len;

        pad_width = 0;
        if (byte_enabled && BYTE_field_width > 0) {
            pad_width = (size_t)(BYTE_digits_per_octet + BYTE_separator_size);
        }

        record_len = (size_t)DUMP_record_length;

        in_cap = (DUMP_input_maxbuf > 0) ? (size_t)DUMP_input_maxbuf : 65536U;
        if (in_cap < 65536U) {
            in_cap = 65536U;
        }
        if (in_cap < record_len) {
            in_cap = record_len;
        } else {
            in_cap = (in_cap / record_len) * record_len;
        }

        max_record_bytes = 64U + record_sep_len;
        if (addr_enabled) {
            max_record_bytes += addr_prefix_len + (size_t)ADDR_digits + addr_suffix_len;
        }
        if (byte_enabled) {
            max_record_bytes += byte_prefix_len + byte_suffix_len +
                record_len * (max_byte_entry_len + byte_sep_len + pad_width);
        }
        if (text_enabled) {
            max_record_bytes += text_prefix_len + text_suffix_len +
                record_len * (max_text_entry_len + text_sep_len);
        }

        out_cap = 65536U;
        if (out_cap < max_record_bytes * 2U) {
            out_cap = max_record_bytes * 2U;
        }

        in_buffer = xmalloc(in_cap);
        out_buffer = xmalloc(out_cap);
        out_len = 0;
        carry = 0;

        address = DUMP_output_start;
        limit_reads = (DUMP_input_read > 0);
        remaining = DUMP_input_read;

        while (true) {
            space = in_cap - carry;
            if (limit_reads) {
                if (remaining <= 0) {
                    count = 0;
                } else {
                    request = (remaining < (int64_t)space) ? (size_t)remaining : space;
                    count = fread(in_buffer + carry, 1, request, input);
                    remaining -= (int64_t)count;
                }
            } else {
                count = fread(in_buffer + carry, 1, space, input);
            }

            available = carry + count;
            done_reading = (count == 0);
            offset = 0;

            while (offset < available) {
                rec_count = available - offset;
                if (rec_count < record_len) {
                    if (!done_reading) {
                        break;
                    }
                } else {
                    rec_count = record_len;
                }

                if (out_len + max_record_bytes > out_cap) {
                    if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                        user_error("problem writing output stream: %s", strerror(errno));
                    }
                    out_len = 0;
                }

                rec = in_buffer + offset;
                cursor = out_buffer + out_len;

                if (addr_enabled) {
                    if (addr_prefix_len > 0) {
                        memcpy(cursor, addr_prefix, addr_prefix_len);
                        cursor += addr_prefix_len;
                    }
                    cursor += dump_formatted_address(address, cursor);
                    if (addr_suffix_len > 0) {
                        memcpy(cursor, addr_suffix, addr_suffix_len);
                        cursor += addr_suffix_len;
                    }
                }

                if (byte_enabled) {
                    if (byte_prefix_len > 0) {
                        memcpy(cursor, byte_prefix, byte_prefix_len);
                        cursor += byte_prefix_len;
                    }
                    b = rec[0];
                    len = bmap_len[b];
                    memcpy(cursor, bmap[b], len);
                    cursor += len;

                    if (byte_sep_len == 1) {
                        sep_char = byte_separator[0];
                        for (index = 1; index < rec_count; index++) {
                            *cursor++ = sep_char;
                            b = rec[index];
                            len = bmap_len[b];
                            memcpy(cursor, bmap[b], len);
                            cursor += len;
                        }
                    } else if (byte_sep_len > 0) {
                        for (index = 1; index < rec_count; index++) {
                            memcpy(cursor, byte_separator, byte_sep_len);
                            cursor += byte_sep_len;
                            b = rec[index];
                            len = bmap_len[b];
                            memcpy(cursor, bmap[b], len);
                            cursor += len;
                        }
                    } else {
                        for (index = 1; index < rec_count; index++) {
                            b = rec[index];
                            len = bmap_len[b];
                            memcpy(cursor, bmap[b], len);
                            cursor += len;
                        }
                    }

                    if (rec_count < record_len && pad_width > 0) {
                        //
                        // Space-pad a short final BYTE field in WIDE layout so
                        // the trailing TEXT field starts in the aligned column.
                        //
                        pad_bytes = (record_len - rec_count) * pad_width;
                        memset(cursor, ' ', pad_bytes);
                        cursor += pad_bytes;
                    }

                    if (byte_suffix_len > 0) {
                        memcpy(cursor, byte_suffix, byte_suffix_len);
                        cursor += byte_suffix_len;
                    }
                }

                if (text_enabled) {
                    if (text_prefix_len > 0) {
                        memcpy(cursor, text_prefix, text_prefix_len);
                        cursor += text_prefix_len;
                    }

                    if (text_sep_len == 0) {
                        for (index = 0; index < rec_count; index++) {
                            b = rec[index];
                            len = tmap_len[b];
                            memcpy(cursor, tmap[b], len);
                            cursor += len;
                        }
                    } else {
                        b = rec[0];
                        len = tmap_len[b];
                        memcpy(cursor, tmap[b], len);
                        cursor += len;
                        for (index = 1; index < rec_count; index++) {
                            memcpy(cursor, text_separator, text_sep_len);
                            cursor += text_sep_len;
                            b = rec[index];
                            len = tmap_len[b];
                            memcpy(cursor, tmap[b], len);
                            cursor += len;
                        }
                    }

                    if (text_suffix_len > 0) {
                        memcpy(cursor, text_suffix, text_suffix_len);
                        cursor += text_suffix_len;
                    }
                }

                if (record_sep_len > 0) {
                    memcpy(cursor, record_separator, record_sep_len);
                    cursor += record_sep_len;
                }

                out_len = (size_t)(cursor - out_buffer);
                offset += rec_count;
                address += (int64_t)rec_count;
            }

            if (done_reading) {
                break;
            }

            carry = available - offset;
            if (carry > 0 && offset > 0) {
                memmove(in_buffer, in_buffer + offset, carry);
            }
        }

        if (out_len > 0) {
            if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                user_error("problem writing output stream: %s", strerror(errno));
            }
        }

        free(out_buffer);
        free(in_buffer);
        free(text_prefix);
        free(byte_suffix);
        free(byte_prefix);
        free(addr_suffix);
    } else {
        internal_error("single record dump has not been handled properly");
    }
}


static void
dump_all_single_record(FILE *input, FILE *output) {

    StringBuffer text_buffer;
    char *const *bmap;
    char *const *tmap;
    const size_t *bmap_len;
    const size_t *tmap_len;
    unsigned char *buffer;
    const char *addr_prefix;
    const char *byte_separator;
    const char *current_byte_prefix;
    const char *current_text_prefix;
    const char *text_separator;
    const char *text_suffix;
    char *addr_suffix;
    char *byte_prefix_init;
    char *byte_suffix;
    char *out_buffer;
    char *text_prefix_init;
    int64_t address;
    int64_t remaining;
    size_t addr_len;
    size_t addr_prefix_len;
    size_t addr_suffix_len;
    size_t byte_sep_len;
    size_t chunk_limit;
    size_t count;
    size_t current_byte_prefix_len;
    size_t current_text_prefix_len;
    size_t index;
    size_t len;
    size_t max_item_bytes;
    size_t out_cap;
    size_t out_len;
    size_t request;
    size_t text_sep_len;
    unsigned char b;
    bool addr_enabled;
    bool buffer_text;
    bool byte_enabled;
    bool limit_reads;
    bool looped;
    bool text_enabled;

    //
    // Dumps the entire requested input stream as a single record (--length=0).
    // When both BYTE and TEXT fields are active, BYTE output streams through
    // out_buffer while TEXT output accumulates in text_buffer and prints after
    // the BYTE field finishes; when only one of BYTE or TEXT is active, chunks
    // stream directly through out_buffer without buffering the whole file.
    //

    if (DUMP_record_length == 0) {
        addr_prefix = ADDR_prefix;
        addr_suffix = xasprintf("%s%s", ADDR_suffix, ADDR_field_separator);
        byte_prefix_init = xasprintf("%s%s", BYTE_indent, BYTE_prefix);
        byte_separator = BYTE_separator;
        byte_suffix = xasprintf("%s%s", BYTE_suffix, BYTE_field_separator);
        text_prefix_init = xasprintf("%s%s", TEXT_indent, TEXT_prefix);
        text_separator = TEXT_separator;
        text_suffix = TEXT_suffix;

        addr_prefix_len = strlen(addr_prefix);
        addr_suffix_len = strlen(addr_suffix);
        byte_sep_len = strlen(byte_separator);
        text_sep_len = strlen(text_separator);

        current_byte_prefix = byte_prefix_init;
        current_byte_prefix_len = strlen(byte_prefix_init);
        current_text_prefix = text_prefix_init;
        current_text_prefix_len = strlen(text_prefix_init);

        addr_enabled = (ADDR_format != NULL && ADDR_format[0] != '\0');
        byte_enabled = (byte_map != NULL);
        text_enabled = (text_map != NULL);
        buffer_text = (byte_enabled && text_enabled);

        bmap = byte_map;
        tmap = text_map;
        bmap_len = byte_map_len;
        tmap_len = text_map_len;

        max_item_bytes = 64U + addr_prefix_len + (size_t)ADDR_digits + addr_suffix_len +
            current_byte_prefix_len + current_text_prefix_len +
            byte_sep_len + text_sep_len + max_byte_entry_len + max_text_entry_len;

        out_cap = 65536U;
        if (out_cap < max_item_bytes * 2U) {
            out_cap = max_item_bytes * 2U;
        }
        out_buffer = xmalloc(out_cap);
        out_len = 0;

        sb_init(&text_buffer);
        chunk_limit = (DUMP_input_maxbuf > 0) ? (size_t)DUMP_input_maxbuf : 65536U;
        buffer = xmalloc(chunk_limit);
        address = DUMP_output_start;
        limit_reads = (DUMP_input_read > 0);
        remaining = DUMP_input_read;
        looped = false;

        while (true) {
            if (limit_reads) {
                if (remaining <= 0) {
                    break;
                }
                request = (remaining < (int64_t)chunk_limit) ? (size_t)remaining : chunk_limit;
            } else {
                request = chunk_limit;
            }

            count = fread(buffer, 1, request, input);
            if (count == 0) {
                break;
            }
            if (limit_reads) {
                remaining -= (int64_t)count;
            }

            if (addr_enabled) {
                if (out_len + max_item_bytes > out_cap) {
                    if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                        user_error("problem writing output stream: %s", strerror(errno));
                    }
                    out_len = 0;
                }
                if (addr_prefix_len > 0) {
                    memcpy(out_buffer + out_len, addr_prefix, addr_prefix_len);
                    out_len += addr_prefix_len;
                }
                addr_len = dump_formatted_address(address, out_buffer + out_len);
                out_len += addr_len;
                if (addr_suffix_len > 0) {
                    memcpy(out_buffer + out_len, addr_suffix, addr_suffix_len);
                    out_len += addr_suffix_len;
                }
                addr_enabled = false;
            }

            if (byte_enabled) {
                if (out_len + current_byte_prefix_len + max_byte_entry_len > out_cap) {
                    if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                        user_error("problem writing output stream: %s", strerror(errno));
                    }
                    out_len = 0;
                }
                if (current_byte_prefix_len > 0) {
                    memcpy(out_buffer + out_len, current_byte_prefix, current_byte_prefix_len);
                    out_len += current_byte_prefix_len;
                }
                b = buffer[0];
                len = bmap_len[b];
                memcpy(out_buffer + out_len, bmap[b], len);
                out_len += len;

                for (index = 1; index < count; index++) {
                    if (out_len + byte_sep_len + max_byte_entry_len > out_cap) {
                        if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                            user_error("problem writing output stream: %s", strerror(errno));
                        }
                        out_len = 0;
                    }
                    if (byte_sep_len > 0) {
                        memcpy(out_buffer + out_len, byte_separator, byte_sep_len);
                        out_len += byte_sep_len;
                    }
                    b = buffer[index];
                    len = bmap_len[b];
                    memcpy(out_buffer + out_len, bmap[b], len);
                    out_len += len;
                }
                current_byte_prefix = byte_separator;
                current_byte_prefix_len = byte_sep_len;
            }

            if (text_enabled) {
                if (buffer_text) {
                    sb_append_n(&text_buffer, current_text_prefix, current_text_prefix_len);
                    b = buffer[0];
                    sb_append_n(&text_buffer, tmap[b], tmap_len[b]);
                    for (index = 1; index < count; index++) {
                        if (text_sep_len > 0) {
                            sb_append_n(&text_buffer, text_separator, text_sep_len);
                        }
                        b = buffer[index];
                        sb_append_n(&text_buffer, tmap[b], tmap_len[b]);
                    }
                } else {
                    if (out_len + current_text_prefix_len + max_text_entry_len > out_cap) {
                        if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                            user_error("problem writing output stream: %s", strerror(errno));
                        }
                        out_len = 0;
                    }
                    if (current_text_prefix_len > 0) {
                        memcpy(out_buffer + out_len, current_text_prefix, current_text_prefix_len);
                        out_len += current_text_prefix_len;
                    }
                    b = buffer[0];
                    len = tmap_len[b];
                    memcpy(out_buffer + out_len, tmap[b], len);
                    out_len += len;

                    for (index = 1; index < count; index++) {
                        if (out_len + text_sep_len + max_text_entry_len > out_cap) {
                            if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                                user_error("problem writing output stream: %s", strerror(errno));
                            }
                            out_len = 0;
                        }
                        if (text_sep_len > 0) {
                            memcpy(out_buffer + out_len, text_separator, text_sep_len);
                            out_len += text_sep_len;
                        }
                        b = buffer[index];
                        len = tmap_len[b];
                        memcpy(out_buffer + out_len, tmap[b], len);
                        out_len += len;
                    }
                }
                current_text_prefix = text_separator;
                current_text_prefix_len = text_sep_len;
            }

            looped = true;
        }

        if (out_len > 0) {
            if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                user_error("problem writing output stream: %s", strerror(errno));
            }
        }

        if (looped) {
            if (byte_enabled) {
                fputs(byte_suffix, output);
                if (text_enabled) {
                    if (text_buffer.data != NULL && text_buffer.length > 0) {
                        if (fwrite(text_buffer.data, 1, text_buffer.length, output) != text_buffer.length) {
                            user_error("problem writing output stream: %s", strerror(errno));
                        }
                    }
                    fputs(text_suffix, output);
                }
            } else {
                fputs(text_suffix, output);
            }
            fputs(DUMP_record_separator, output);
        }

        sb_free(&text_buffer);
        free(buffer);
        free(out_buffer);
        free(text_prefix_init);
        free(byte_suffix);
        free(byte_prefix_init);
        free(addr_suffix);
    } else {
        internal_error("this function can only be called to dump bytes as a single record");
    }
}


static void
dump_byte_field(FILE *input, FILE *output) {

    char *const *bmap;
    const size_t *bmap_len;
    const unsigned char *rec;
    unsigned char *in_buffer;
    const char *byte_separator;
    const char *record_separator;
    char *byte_prefix;
    char *byte_suffix;
    char *cursor;
    char *out_buffer;
    int64_t remaining;
    size_t available;
    size_t byte_prefix_len;
    size_t byte_sep_len;
    size_t byte_suffix_len;
    size_t carry;
    size_t count;
    size_t in_cap;
    size_t index;
    size_t len;
    size_t max_record_bytes;
    size_t offset;
    size_t out_cap;
    size_t out_len;
    size_t rec_count;
    size_t record_len;
    size_t record_sep_len;
    size_t request;
    size_t space;
    unsigned char b;
    char sep_char;
    bool complex_fmt;
    bool done_reading;
    bool limit_reads;

    //
    // Specialized fast path used when the BYTE field is the only active field
    // in fixed-length record dumps (--addr=empty --text=empty).
    //

    if (DUMP_record_length > 0) {
        if (byte_map != NULL) {
            bmap = byte_map;
            bmap_len = byte_map_len;
            record_len = (size_t)DUMP_record_length;

            complex_fmt = (BYTE_separator[0] != '\0' || BYTE_prefix[0] != '\0' ||
                           BYTE_indent[0] != '\0' || BYTE_suffix[0] != '\0');

            byte_prefix = xasprintf("%s%s", BYTE_indent, BYTE_prefix);
            byte_separator = BYTE_separator;
            byte_suffix = xasprintf("%s%s", BYTE_suffix, DUMP_record_separator);
            record_separator = DUMP_record_separator;

            byte_prefix_len = strlen(byte_prefix);
            byte_sep_len = strlen(byte_separator);
            byte_suffix_len = strlen(byte_suffix);
            record_sep_len = strlen(record_separator);

            in_cap = (DUMP_input_maxbuf > 0) ? (size_t)DUMP_input_maxbuf : 65536U;
            if (in_cap < 65536U) {
                in_cap = 65536U;
            }
            if (in_cap < record_len) {
                in_cap = record_len;
            } else {
                in_cap = (in_cap / record_len) * record_len;
            }

            max_record_bytes = byte_prefix_len + byte_suffix_len + record_sep_len +
                record_len * (max_byte_entry_len + byte_sep_len);

            out_cap = 65536U;
            if (out_cap < max_record_bytes * 2U) {
                out_cap = max_record_bytes * 2U;
            }

            in_buffer = xmalloc(in_cap);
            out_buffer = xmalloc(out_cap);
            out_len = 0;
            carry = 0;

            limit_reads = (DUMP_input_read > 0);
            remaining = DUMP_input_read;

            while (true) {
                space = in_cap - carry;
                if (limit_reads) {
                    if (remaining <= 0) {
                        count = 0;
                    } else {
                        request = (remaining < (int64_t)space) ? (size_t)remaining : space;
                        count = fread(in_buffer + carry, 1, request, input);
                        remaining -= (int64_t)count;
                    }
                } else {
                    count = fread(in_buffer + carry, 1, space, input);
                }

                available = carry + count;
                done_reading = (count == 0);
                offset = 0;

                while (offset < available) {
                    rec_count = available - offset;
                    if (rec_count < record_len) {
                        if (!done_reading) {
                            break;
                        }
                    } else {
                        rec_count = record_len;
                    }

                    if (out_len + max_record_bytes > out_cap) {
                        if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                            user_error("problem writing output stream: %s", strerror(errno));
                        }
                        out_len = 0;
                    }

                    rec = in_buffer + offset;
                    cursor = out_buffer + out_len;

                    if (complex_fmt) {
                        if (byte_prefix_len > 0) {
                            memcpy(cursor, byte_prefix, byte_prefix_len);
                            cursor += byte_prefix_len;
                        }
                        b = rec[0];
                        len = bmap_len[b];
                        memcpy(cursor, bmap[b], len);
                        cursor += len;

                        if (byte_sep_len == 1) {
                            sep_char = byte_separator[0];
                            for (index = 1; index < rec_count; index++) {
                                *cursor++ = sep_char;
                                b = rec[index];
                                len = bmap_len[b];
                                memcpy(cursor, bmap[b], len);
                                cursor += len;
                            }
                        } else if (byte_sep_len > 0) {
                            for (index = 1; index < rec_count; index++) {
                                memcpy(cursor, byte_separator, byte_sep_len);
                                cursor += byte_sep_len;
                                b = rec[index];
                                len = bmap_len[b];
                                memcpy(cursor, bmap[b], len);
                                cursor += len;
                            }
                        } else {
                            for (index = 1; index < rec_count; index++) {
                                b = rec[index];
                                len = bmap_len[b];
                                memcpy(cursor, bmap[b], len);
                                cursor += len;
                            }
                        }

                        if (byte_suffix_len > 0) {
                            memcpy(cursor, byte_suffix, byte_suffix_len);
                            cursor += byte_suffix_len;
                        }
                    } else {
                        for (index = 0; index < rec_count; index++) {
                            b = rec[index];
                            len = bmap_len[b];
                            memcpy(cursor, bmap[b], len);
                            cursor += len;
                        }
                        if (record_sep_len > 0) {
                            memcpy(cursor, record_separator, record_sep_len);
                            cursor += record_sep_len;
                        }
                    }

                    out_len = (size_t)(cursor - out_buffer);
                    offset += rec_count;
                }

                if (done_reading) {
                    break;
                }

                carry = available - offset;
                if (carry > 0 && offset > 0) {
                    memmove(in_buffer, in_buffer + offset, carry);
                }
            }

            if (out_len > 0) {
                if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                    user_error("problem writing output stream: %s", strerror(errno));
                }
            }

            free(out_buffer);
            free(in_buffer);
            free(byte_suffix);
            free(byte_prefix);
        } else {
            internal_error("byte mapping array has not been initialized");
        }
    } else {
        internal_error("single record dump has not been handled properly");
    }
}


static size_t
dump_formatted_address(int64_t address, char *dest) {

    uint64_t uaddr;
    size_t index;
    size_t length;
    size_t offset;
    size_t target_size;
    size_t written_len;
    int written;
    bool zero_pad;

    //
    // Formats a record address into pre-padded addr_buffer from least
    // significant digit to most significant digit and copies the result into
    // dest, avoiding snprintf() format-parsing overhead on every record
    // (mirroring Java's dumpFormattedAddress()).
    //
    // NOTE - passing --debug=addresses leaves addr_map NULL and forces the
    // snprintf() branch below so the two approaches can be benchmarked directly
    // on large files (e.g., with --length=16 or --length=1).
    //

    written_len = 0;

    if (addr_map != NULL && address >= 0) {
        length = addr_buffer_length;
        offset = length - (size_t)ADDR_digits;
        if (address > 0) {
            uaddr = (uint64_t)address;
            index = length;
            if (ADDR_radix == 8) {
                while (uaddr > 0) {
                    addr_buffer[--index] = addr_map[uaddr % 8U];
                    uaddr /= 8U;
                }
            } else if (ADDR_radix == 10) {
                while (uaddr > 0) {
                    addr_buffer[--index] = addr_map[uaddr % 10U];
                    uaddr /= 10U;
                }
            } else if (ADDR_radix == 16) {
                while (uaddr > 0) {
                    addr_buffer[--index] = addr_map[uaddr % 16U];
                    uaddr /= 16U;
                }
            } else {
                internal_error("radix %s has not been implemented", delimit_int(ADDR_radix));
            }

            if (offset < index) {
                written_len = (size_t)ADDR_digits;
                memcpy(dest, addr_buffer + offset, written_len);
            } else {
                written_len = length - index;
                memcpy(dest, addr_buffer + index, written_len);
            }
        } else {
            addr_buffer[length - 1] = '0';
            written_len = (size_t)ADDR_digits;
            memcpy(dest, addr_buffer + offset, written_len);
        }
    } else {
        target_size = (size_t)ADDR_digits + 32U;
        zero_pad = (ADDR_padding[0] == '0');
        uaddr = (uint64_t)address;

        if (ADDR_radix == 8) {
            written = snprintf(
                dest,
                target_size,
                zero_pad ? "%0*" PRIo64 : "%*" PRIo64,
                ADDR_digits,
                uaddr
            );
        } else if (ADDR_radix == 10) {
            written = snprintf(
                dest,
                target_size,
                zero_pad ? "%0*" PRId64 : "%*" PRId64,
                ADDR_digits,
                address
            );
        } else if (ADDR_radix == 16) {
            if (strcmp(ADDR_output, "HEX-UPPER") == 0) {
                written = snprintf(
                    dest,
                    target_size,
                    zero_pad ? "%0*" PRIX64 : "%*" PRIX64,
                    ADDR_digits,
                    uaddr
                );
            } else {
                written = snprintf(
                    dest,
                    target_size,
                    zero_pad ? "%0*" PRIx64 : "%*" PRIx64,
                    ADDR_digits,
                    uaddr
                );
            }
        } else {
            written = 0;
            internal_error("radix %s has not been implemented", delimit_int(ADDR_radix));
        }

        if (written > 0) {
            written_len = (size_t)written;
        }
    }

    return(written_len);
}


static void
dump_text_field(FILE *input, FILE *output) {

    char *const *tmap;
    const size_t *tmap_len;
    const unsigned char *rec;
    unsigned char *in_buffer;
    const char *record_separator;
    const char *text_separator;
    char *cursor;
    char *out_buffer;
    char *text_prefix;
    char *text_suffix;
    int64_t remaining;
    size_t available;
    size_t carry;
    size_t count;
    size_t in_cap;
    size_t index;
    size_t len;
    size_t max_record_bytes;
    size_t offset;
    size_t out_cap;
    size_t out_len;
    size_t rec_count;
    size_t record_len;
    size_t record_sep_len;
    size_t request;
    size_t space;
    size_t text_prefix_len;
    size_t text_sep_len;
    size_t text_suffix_len;
    unsigned char b;
    bool complex_fmt;
    bool done_reading;
    bool limit_reads;

    //
    // Specialized fast path used when the TEXT field is the only active field
    // in fixed-length record dumps (--addr=empty --byte=empty).
    //

    if (DUMP_record_length > 0) {
        if (text_map != NULL) {
            tmap = text_map;
            tmap_len = text_map_len;
            record_len = (size_t)DUMP_record_length;

            complex_fmt = (TEXT_separator[0] != '\0' || TEXT_prefix[0] != '\0' ||
                           TEXT_indent[0] != '\0' || TEXT_suffix[0] != '\0');

            text_prefix = xasprintf("%s%s", TEXT_indent, TEXT_prefix);
            text_separator = TEXT_separator;
            text_suffix = xasprintf("%s%s", TEXT_suffix, DUMP_record_separator);
            record_separator = DUMP_record_separator;

            text_prefix_len = strlen(text_prefix);
            text_sep_len = strlen(text_separator);
            text_suffix_len = strlen(text_suffix);
            record_sep_len = strlen(record_separator);

            in_cap = (DUMP_input_maxbuf > 0) ? (size_t)DUMP_input_maxbuf : 65536U;
            if (in_cap < 65536U) {
                in_cap = 65536U;
            }
            if (in_cap < record_len) {
                in_cap = record_len;
            } else {
                in_cap = (in_cap / record_len) * record_len;
            }

            max_record_bytes = text_prefix_len + text_suffix_len + record_sep_len +
                record_len * (max_text_entry_len + text_sep_len);

            out_cap = 65536U;
            if (out_cap < max_record_bytes * 2U) {
                out_cap = max_record_bytes * 2U;
            }

            in_buffer = xmalloc(in_cap);
            out_buffer = xmalloc(out_cap);
            out_len = 0;
            carry = 0;

            limit_reads = (DUMP_input_read > 0);
            remaining = DUMP_input_read;

            while (true) {
                space = in_cap - carry;
                if (limit_reads) {
                    if (remaining <= 0) {
                        count = 0;
                    } else {
                        request = (remaining < (int64_t)space) ? (size_t)remaining : space;
                        count = fread(in_buffer + carry, 1, request, input);
                        remaining -= (int64_t)count;
                    }
                } else {
                    count = fread(in_buffer + carry, 1, space, input);
                }

                available = carry + count;
                done_reading = (count == 0);
                offset = 0;

                while (offset < available) {
                    rec_count = available - offset;
                    if (rec_count < record_len) {
                        if (!done_reading) {
                            break;
                        }
                    } else {
                        rec_count = record_len;
                    }

                    if (out_len + max_record_bytes > out_cap) {
                        if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                            user_error("problem writing output stream: %s", strerror(errno));
                        }
                        out_len = 0;
                    }

                    rec = in_buffer + offset;
                    cursor = out_buffer + out_len;

                    if (complex_fmt) {
                        if (text_prefix_len > 0) {
                            memcpy(cursor, text_prefix, text_prefix_len);
                            cursor += text_prefix_len;
                        }

                        if (text_sep_len == 0) {
                            for (index = 0; index < rec_count; index++) {
                                b = rec[index];
                                len = tmap_len[b];
                                memcpy(cursor, tmap[b], len);
                                cursor += len;
                            }
                        } else {
                            b = rec[0];
                            len = tmap_len[b];
                            memcpy(cursor, tmap[b], len);
                            cursor += len;
                            for (index = 1; index < rec_count; index++) {
                                memcpy(cursor, text_separator, text_sep_len);
                                cursor += text_sep_len;
                                b = rec[index];
                                len = tmap_len[b];
                                memcpy(cursor, tmap[b], len);
                                cursor += len;
                            }
                        }

                        if (text_suffix_len > 0) {
                            memcpy(cursor, text_suffix, text_suffix_len);
                            cursor += text_suffix_len;
                        }
                    } else {
                        for (index = 0; index < rec_count; index++) {
                            b = rec[index];
                            len = tmap_len[b];
                            memcpy(cursor, tmap[b], len);
                            cursor += len;
                        }
                        if (record_sep_len > 0) {
                            memcpy(cursor, record_separator, record_sep_len);
                            cursor += record_sep_len;
                        }
                    }

                    out_len = (size_t)(cursor - out_buffer);
                    offset += rec_count;
                }

                if (done_reading) {
                    break;
                }

                carry = available - offset;
                if (carry > 0 && offset > 0) {
                    memmove(in_buffer, in_buffer + offset, carry);
                }
            }

            if (out_len > 0) {
                if (fwrite(out_buffer, 1, out_len, output) != out_len) {
                    user_error("problem writing output stream: %s", strerror(errno));
                }
            }

            free(out_buffer);
            free(in_buffer);
            free(text_suffix);
            free(text_prefix);
        } else {
            internal_error("text mapping array has not been initialized");
        }
    } else {
        internal_error("single record dump has not been handled properly");
    }
}


static void
help(void) {

    size_t count;
    size_t index;

    //
    // Prints the embedded --help documentation lines from bytedump_help.h to
    // standard output.
    //

    count = ARRAY_SIZE(BYTEDUMP_HELP);
    if (count > 0) {
        for (index = 0; index < count; index++) {
            puts(BYTEDUMP_HELP[index]);
        }
    } else if (PROGRAM_USAGE != NULL) {
        printf("%s\n\n", PROGRAM_USAGE);
    }
}


static void
initialize(void) {

    //
    // Runs the post-option initialization pipeline so as many calculations as
    // possible are completed before dumping starts. As in the Bash, Java, and
    // Python versions, the numbered helper names are chosen so their case-
    // independent alphabetical order matches the exact order in which they
    // must execute.
    //

    initialize1_fields();
    initialize2_field_widths();
    initialize3_layout();
    initialize4_maps();
    initialize5_attributes();
}


static void
initialize1_fields(void) {

    //
    // Resolves the selected output styles for the ADDR, TEXT, and BYTE fields,
    // computes locale character counts for prefixes, separators, and suffixes,
    // and enforces record length and empty-field constraints.
    //
    // Bits set in DUMP_field_flags represent the fields included in the dump;
    // all three start enabled and are cleared individually when set to EMPTY.
    //

    DUMP_field_flags = ADDR_field_flag | BYTE_field_flag | TEXT_field_flag;

    if (strcmp(ADDR_output, "DECIMAL") == 0) {
        ADDR_format_width = (ADDR_format_width[0] != '\0') ? ADDR_format_width : ADDR_format_width_default;
        ADDR_format = xasprintf("%%%sd", ADDR_format_width);
        ADDR_digits = parse_decimal_int(ADDR_format_width);
        ADDR_radix = 10;
    } else if (strcmp(ADDR_output, "EMPTY") == 0) {
        ADDR_format_width = "0";
        ADDR_format = "";
        ADDR_digits = 0;
        ADDR_radix = 0;
        DUMP_field_flags &= ~ADDR_field_flag;
    } else if (strcmp(ADDR_output, "HEX-LOWER") == 0) {
        ADDR_format_width = (ADDR_format_width[0] != '\0') ? ADDR_format_width : ADDR_format_width_default;
        ADDR_format = xasprintf("%%%sx", ADDR_format_width);
        ADDR_digits = parse_decimal_int(ADDR_format_width);
        ADDR_radix = 16;
    } else if (strcmp(ADDR_output, "HEX-UPPER") == 0) {
        ADDR_format_width = (ADDR_format_width[0] != '\0') ? ADDR_format_width : ADDR_format_width_default;
        ADDR_format = xasprintf("%%%sX", ADDR_format_width);
        ADDR_digits = parse_decimal_int(ADDR_format_width);
        ADDR_radix = 16;
    } else if (strcmp(ADDR_output, "OCTAL") == 0) {
        ADDR_format_width = (ADDR_format_width[0] != '\0') ? ADDR_format_width : ADDR_format_width_default;
        ADDR_format = xasprintf("%%%so", ADDR_format_width);
        ADDR_digits = parse_decimal_int(ADDR_format_width);
        ADDR_radix = 8;
    } else if (strcmp(ADDR_output, "XXD") == 0) {
        ADDR_output = "HEX-LOWER";
        ADDR_format_width = (ADDR_format_width[0] != '\0') ? ADDR_format_width : ADDR_format_width_default_xxd;
        ADDR_format = xasprintf("%%%sx", ADDR_format_width);
        ADDR_digits = parse_decimal_int(ADDR_format_width);
        ADDR_radix = 16;
    } else {
        internal_error("address output %s has not been implemented", delimit(ADDR_output));
    }

    if (ADDR_format_width_limit > 0) {
        if (ADDR_digits > ADDR_format_width_limit) {
            user_error(
                "address width %s exceeds the internal limit of %s",
                delimit(ADDR_format_width),
                delimit_int(ADDR_format_width_limit)
            );
        }
    }

    //
    // Measure prefixes, suffixes, and separators in locale characters rather
    // than raw strlen() bytes so multibyte UTF-8 strings align properly.
    //

    ADDR_prefix_size = locale_char_length(ADDR_prefix);
    ADDR_suffix_size = locale_char_length(ADDR_suffix);
    ADDR_field_separator_size = locale_char_length(ADDR_field_separator);
    ADDR_padding = (ADDR_format_width[0] == '0') ? "0" : " ";

    //
    // TEXT field initializations.
    //

    if (strcmp(TEXT_output, "ASCII") == 0) {
        TEXT_map = "ASCII_TEXT_MAP";
        TEXT_chars_per_octet = 1;
        TEXT_unexpanded_string = "?";
    } else if (strcmp(TEXT_output, "CARET") == 0) {
        TEXT_map = "CARET_TEXT_MAP";
        TEXT_chars_per_octet = 2;
        TEXT_unexpanded_string = "??";
    } else if (strcmp(TEXT_output, "CARET_ESCAPE") == 0) {
        TEXT_map = "CARET_ESCAPE_TEXT_MAP";
        TEXT_chars_per_octet = 2;
        TEXT_unexpanded_string = "??";
    } else if (strcmp(TEXT_output, "EMPTY") == 0) {
        TEXT_map = "";
        TEXT_chars_per_octet = 0;
        TEXT_unexpanded_string = "";
        BYTE_field_separator = "";
        DUMP_layout = DUMP_layout_default;
        DUMP_field_flags &= ~TEXT_field_flag;
    } else if (strcmp(TEXT_output, "UNICODE") == 0) {
        TEXT_map = "UNICODE_TEXT_MAP";
        TEXT_chars_per_octet = 1;
        TEXT_unexpanded_string = "?";
    } else if (strcmp(TEXT_output, "XXD") == 0) {
        TEXT_output = "ASCII";
        TEXT_map = "ASCII_TEXT_MAP";
        TEXT_chars_per_octet = 1;
        TEXT_unexpanded_string = "?";
    } else {
        internal_error("text output %s has not been implemented", delimit(TEXT_output));
    }

    TEXT_prefix_size = locale_char_length(TEXT_prefix);
    TEXT_suffix_size = locale_char_length(TEXT_suffix);
    TEXT_separator_size = locale_char_length(TEXT_separator);

    //
    // BYTE field initializations.
    //

    if (strcmp(BYTE_output, "BINARY") == 0) {
        BYTE_map = "BINARY_BYTE_MAP";
        BYTE_digits_per_octet = 8;
    } else if (strcmp(BYTE_output, "DECIMAL") == 0) {
        BYTE_map = "DECIMAL_BYTE_MAP";
        BYTE_digits_per_octet = 3;
    } else if (strcmp(BYTE_output, "EMPTY") == 0) {
        if (strcmp(TEXT_output, "EMPTY") != 0) {
            BYTE_map = "";
            BYTE_digits_per_octet = 0;
            DUMP_layout = DUMP_layout_default;
            DUMP_field_flags &= ~BYTE_field_flag;
        } else {
            user_error("byte and text fields can't both be empty");
        }
    } else if (strcmp(BYTE_output, "HEX-LOWER") == 0) {
        BYTE_map = "HEX_LOWER_BYTE_MAP";
        BYTE_digits_per_octet = 2;
    } else if (strcmp(BYTE_output, "HEX-UPPER") == 0) {
        BYTE_map = "HEX_UPPER_BYTE_MAP";
        BYTE_digits_per_octet = 2;
    } else if (strcmp(BYTE_output, "OCTAL") == 0) {
        BYTE_map = "OCTAL_BYTE_MAP";
        BYTE_digits_per_octet = 3;
    } else if (strcmp(BYTE_output, "XXD") == 0) {
        BYTE_output = "HEX-LOWER";
        BYTE_map = "HEX_LOWER_BYTE_MAP";
        BYTE_digits_per_octet = 2;
    } else {
        internal_error("byte output %s has not been implemented", delimit(BYTE_output));
    }

    BYTE_prefix_size = locale_char_length(BYTE_prefix);
    BYTE_suffix_size = locale_char_length(BYTE_suffix);
    BYTE_separator_size = locale_char_length(BYTE_separator);

    if (DUMP_record_length_limit > 0) {
        if (DUMP_record_length > DUMP_record_length_limit) {
            user_error(
                "requested record length %s exceeds the internal buffer limit of %s bytes",
                delimit_int(DUMP_record_length),
                delimit_int(DUMP_record_length_limit)
            );
        }
    }
}


static void
initialize2_field_widths(void) {

    //
    // Determines whether a short final record in dump_all() needs space
    // padding after its last byte so the trailing TEXT field starts in the
    // proper column. Padding is skipped (BYTE_field_width = 0) when either
    // BYTE or TEXT is empty, when layout is NARROW, or for single-record
    // dumps.
    //

    if (DUMP_record_length > 0) {
        if (strcmp(BYTE_output, "EMPTY") == 0 ||
            strcmp(TEXT_output, "EMPTY") == 0 ||
            strcmp(DUMP_layout, "NARROW") == 0) {
            BYTE_field_width = 0;
        } else {
            BYTE_field_width =
                DUMP_record_length * (BYTE_digits_per_octet + BYTE_separator_size) - BYTE_separator_size;
        }
    } else {
        BYTE_field_width = 0;
    }
}


static void
initialize3_layout(void) {

    char *pad;
    int padding;

    //
    // Configures WIDE or NARROW record layout. WIDE prints ADDR, BYTE, and
    // TEXT side by side on one line. NARROW prints ADDR and BYTE on the first
    // line and places TEXT on the next line, adjusting indents, prefixes, and
    // separators so every text representation lands right-justified directly
    // beneath its corresponding byte in the BYTE field.
    //

    if (strcmp(DUMP_layout, "NARROW") == 0) {
        BYTE_field_separator = "\n";

        //
        // Match the starting column of the BYTE and TEXT prefixes.
        //

        padding = BYTE_prefix_size - TEXT_prefix_size;
        if (padding > 0) {
            pad = spaces_string(padding);
            TEXT_indent = xasprintf("%s%s", TEXT_indent, pad);
            free(pad);
        } else if (padding < 0) {
            pad = spaces_string(-padding);
            BYTE_indent = xasprintf("%s%s", BYTE_indent, pad);
            free(pad);
        }

        //
        // Stretch BYTE_separator or TEXT_separator so consecutive columns have
        // identical stride on both lines.
        //

        padding = BYTE_digits_per_octet - TEXT_chars_per_octet + BYTE_separator_size - TEXT_separator_size;
        if (padding > 0) {
            pad = spaces_string(padding);
            TEXT_separator = xasprintf("%s%s", TEXT_separator, pad);
            free(pad);
            TEXT_separator_size = locale_char_length(TEXT_separator);
        } else if (padding < 0) {
            pad = spaces_string(-padding);
            BYTE_separator = xasprintf("%s%s", BYTE_separator, pad);
            free(pad);
            BYTE_separator_size = locale_char_length(BYTE_separator);
        }

        //
        // Right-align the first TEXT entry beneath the first BYTE entry.
        //

        padding = BYTE_digits_per_octet - TEXT_chars_per_octet;
        if (padding > 0) {
            pad = spaces_string(padding);
            TEXT_prefix = xasprintf("%s%s", TEXT_prefix, pad);
            free(pad);
            TEXT_prefix_size = locale_char_length(TEXT_prefix);
        } else if (padding < 0) {
            internal_error("chars per octet exceeds digits per octet");
        }

        //
        // Shift TEXT_indent past the ADDR field when addresses are displayed.
        //

        if (strcmp(ADDR_output, "EMPTY") != 0) {
            padding = ADDR_prefix_size + ADDR_digits + ADDR_suffix_size + ADDR_field_separator_size;
            if (padding > 0) {
                pad = spaces_string(padding);
                TEXT_indent = xasprintf("%s%s", TEXT_indent, pad);
                free(pad);
            }
        }
    } else if (strcmp(DUMP_layout, "WIDE") != 0) {
        internal_error("layout %s has not been implemented", delimit(DUMP_layout));
    }
}


static void
initialize4_maps(void) {

    RegexManager manager;
    const char *const *source_byte_map;
    const char *const *source_text_map;
    const char *element;
    char *encoded;
    size_t entry_len;
    size_t index;
    uint32_t codepoint;
    char padding_char;

    //
    // Materializes mutable copies of the active BYTE and TEXT mapping arrays
    // (expanding "\\uXXXX" entries into the user's active locale encoding or
    // replacing unencodable entries as a whole with TEXT_unexpanded_string),
    // records precomputed entry byte lengths, and initializes addr_map and
    // addr_buffer for dump_formatted_address().
    //

    max_byte_entry_len = 0;
    max_text_entry_len = 0;

    if (BYTE_map[0] != '\0') {
        if (strcmp(BYTE_map, "BINARY_BYTE_MAP") == 0) {
            source_byte_map = BINARY_BYTE_MAP;
        } else if (strcmp(BYTE_map, "DECIMAL_BYTE_MAP") == 0) {
            source_byte_map = DECIMAL_BYTE_MAP;
        } else if (strcmp(BYTE_map, "HEX_LOWER_BYTE_MAP") == 0) {
            source_byte_map = HEX_LOWER_BYTE_MAP;
        } else if (strcmp(BYTE_map, "HEX_UPPER_BYTE_MAP") == 0) {
            source_byte_map = HEX_UPPER_BYTE_MAP;
        } else if (strcmp(BYTE_map, "OCTAL_BYTE_MAP") == 0) {
            source_byte_map = OCTAL_BYTE_MAP;
        } else {
            source_byte_map = NULL;
            internal_error("%s is not a recognized byte mapping array name", delimit(BYTE_map));
        }

        byte_map = xcalloc(256, sizeof(*byte_map));
        for (index = 0; index < 256; index++) {
            byte_map[index] = xstrdup(source_byte_map[index]);
            entry_len = strlen(byte_map[index]);
            byte_map_len[index] = entry_len;
            if (entry_len > max_byte_entry_len) {
                max_byte_entry_len = entry_len;
            }
        }
    }

    if (TEXT_map[0] != '\0') {
        if (strcmp(TEXT_map, "ASCII_TEXT_MAP") == 0) {
            source_text_map = ASCII_TEXT_MAP;
        } else if (strcmp(TEXT_map, "CARET_TEXT_MAP") == 0) {
            source_text_map = CARET_TEXT_MAP;
        } else if (strcmp(TEXT_map, "CARET_ESCAPE_TEXT_MAP") == 0) {
            source_text_map = CARET_ESCAPE_TEXT_MAP;
        } else if (strcmp(TEXT_map, "UNICODE_TEXT_MAP") == 0) {
            source_text_map = UNICODE_TEXT_MAP;
        } else {
            source_text_map = NULL;
            internal_error("%s is not a recognized text mapping array name", delimit(TEXT_map));
        }

        text_map = xcalloc(256, sizeof(*text_map));
        regex_init(&manager);

        for (index = 0; index < 256; index++) {
            element = source_text_map[index];
            if (regex_matched(&manager, element, "^(.*)(\\\\u([0123456789abcdefABCDEF]{4}))$")) {
                codepoint = (uint32_t)strtoul(regex_group(&manager, 3), NULL, 16);
                encoded = encode_codepoint_to_locale(codepoint);
                if (encoded != NULL) {
                    text_map[index] = xasprintf("%s%s", regex_group(&manager, 1), encoded);
                    free(encoded);
                } else {
                    text_map[index] = xstrdup(
                        (TEXT_unexpanded_string[0] != '\0') ? TEXT_unexpanded_string : "?"
                    );
                }
            } else {
                text_map[index] = xstrdup(element);
            }

            entry_len = strlen(text_map[index]);
            text_map_len[index] = entry_len;
            if (entry_len > max_text_entry_len) {
                max_text_entry_len = entry_len;
            }
        }

        regex_free(&manager);
    }

    //
    // Build addr_map and pre-padded addr_buffer unless --debug=addresses was
    // requested to force snprintf() address formatting.
    //

    if (!DEBUG_addresses) {
        if (strcmp(ADDR_output, "DECIMAL") == 0) {
            addr_map = "0123456789";
        } else if (strcmp(ADDR_output, "HEX-LOWER") == 0) {
            addr_map = "0123456789abcdef";
        } else if (strcmp(ADDR_output, "HEX-UPPER") == 0) {
            addr_map = "0123456789ABCDEF";
        } else if (strcmp(ADDR_output, "OCTAL") == 0) {
            addr_map = "01234567";
        } else {
            addr_map = NULL;
        }

        if (addr_map != NULL) {
            padding_char = (ADDR_padding[0] != '\0') ? ADDR_padding[0] : ' ';
            addr_buffer_length = (ADDR_digits > 63) ? (size_t)ADDR_digits : 63U;
            addr_buffer = xmalloc(addr_buffer_length);
            memset(addr_buffer, (unsigned char)padding_char, addr_buffer_length);
        }
    } else {
        addr_map = NULL;
    }
}


static void
initialize5_attributes(void) {

    RegexManager manager;
    char **byte_table;
    char **field_map;
    size_t *field_map_len;
    size_t *max_entry_len;
    const char *field;
    const char *key;
    const char *layer;
    const char *prefix;
    const char *suffix;
    char *lookup_key;
    char *wrapped;
    size_t slot_index;
    size_t wrapped_len;
    int index;
    int last;

    //
    // Surrounds entries in the active BYTE and TEXT field mapping arrays with
    // the ANSI escape sequences selected by foreground and background command
    // line options, updating the cached entry byte lengths in parallel. Baking
    // escape sequences directly into byte_map and text_map once during
    // initialization keeps the dump loops free of per-byte color branching.
    //

    regex_init(&manager);
    suffix = lookup_string("RESET.attributes", ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE));
    if (suffix == NULL) {
        suffix = "";
    }
    last = 255;

    for (slot_index = 0; slot_index < attribute_tables.count; slot_index++) {
        key = attribute_tables.slots[slot_index].key;
        byte_table = attribute_tables.slots[slot_index].entries;
        if (byte_table != NULL) {
            if (regex_matched(&manager, key, "^(BYTE|TEXT)_(.+)$")) {
                field = regex_group(&manager, 1);
                layer = regex_group(&manager, 2);
                if (strcmp(field, "BYTE") == 0) {
                    field_map = byte_map;
                    field_map_len = byte_map_len;
                    max_entry_len = &max_byte_entry_len;
                } else {
                    field_map = text_map;
                    field_map_len = text_map_len;
                    max_entry_len = &max_text_entry_len;
                }

                if (field_map != NULL) {
                    for (index = 0; index < ATTRIBUTE_TABLE_SIZE; index++) {
                        if (index <= last && byte_table[index] != NULL) {
                            lookup_key = xasprintf("%s.%s", layer, byte_table[index]);
                            prefix = lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE));
                            free(lookup_key);
                            if (prefix != NULL && prefix[0] != '\0') {
                                wrapped = xasprintf("%s%s%s", prefix, field_map[index], suffix);
                                free(field_map[index]);
                                field_map[index] = wrapped;
                                wrapped_len = strlen(wrapped);
                                field_map_len[index] = wrapped_len;
                                if (wrapped_len > *max_entry_len) {
                                    *max_entry_len = wrapped_len;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    regex_free(&manager);
}


int
main(int argc, char **argv) {

    char **remaining_argv;
    int remaining_argc;

    //
    // Top-level driver matching the five-step sequence in the Bash, Java,
    // Python, and Perl implementations. argv[0] is consumed by setup(), while
    // options() processes argv[1..argc-1] and records how many option
    // arguments were consumed before handing the remainder to arguments().
    //

    setup(argc, argv);
    options(argc - 1, argv + 1);
    initialize();
    debug(0, NULL);

    remaining_argc = (argc - 1) - arguments_consumed;
    remaining_argv = (argv + 1) + arguments_consumed;
    arguments(remaining_argc, remaining_argv);

    return(EXIT_SUCCESS);
}


static void
options(int argc, char **argv) {

    RegexManager manager;
    const char *arg;
    const char *attribute;
    const char *comma;
    const char *cursor;
    const char *format_width;
    const char *length;
    const char *number;
    const char *selector;
    const char *spacing;
    const char *style;
    char *lookup_key;
    char *mode;
    char *optarg;
    char *raw_mode;
    char *target;
    int64_t parsed_int64;
    int next;
    int option_id;
    int parsed_int;
    bool done;

    //
    // Processes command line options without getopt(), splitting each argument
    // with the same regular expressions used in the Bash, Java, and Python
    // versions and dispatching top-level options via lookup_keyword().
    //
    // NOTE - arguments supplied to options that set prefixes, separators, and
    // suffixes are validated with is_user_printable() in the user's locale so
    // layout calculations can safely treat every character as printable.
    //

    regex_init(&manager);
    done = false;

    for (next = 0; next < argc; next++) {
        arg = argv[next];
        if (regex_matched(&manager, arg, "^(--[^=-][^=]*=)(.*)$")) {
            target = xstrdup(regex_group(&manager, 1));
            optarg = xstrdup(regex_group(&manager, 2));
        } else if (regex_matched(&manager, arg, "^(--[^=-][^=]*)$")) {
            target = xstrdup(regex_group(&manager, 1));
            optarg = xstrdup("");
        } else {
            target = xstrdup(arg);
            optarg = xstrdup("");
        }

        option_id = lookup_keyword(target, OPTION_KEYWORDS, ARRAY_SIZE(OPTION_KEYWORDS), OPT_UNKNOWN);

        switch (option_id) {
            case OPT_ADDR:
                if (regex_matched(&manager, optarg, "^[ \\t]*(decimal|empty|hex|HEX|octal|xxd)[ \\t]*([:][ \\t]*([0]?[1-9][0-9]*)[ \\t]*)?$")) {
                    style = regex_group(&manager, 1);
                    format_width = regex_group(&manager, 3);
                    if (strcmp(style, "decimal") == 0) {
                        ADDR_output = "DECIMAL";
                    } else if (strcmp(style, "empty") == 0) {
                        ADDR_output = "EMPTY";
                    } else if (strcmp(style, "hex") == 0) {
                        ADDR_output = "HEX-LOWER";
                    } else if (strcmp(style, "HEX") == 0) {
                        ADDR_output = "HEX-UPPER";
                    } else if (strcmp(style, "octal") == 0) {
                        ADDR_output = "OCTAL";
                    } else if (strcmp(style, "xxd") == 0) {
                        ADDR_output = "XXD";
                    } else {
                        internal_error("option %s has not been completely implemented", delimit(arg));
                    }

                    if (format_width != NULL) {
                        if (parse_decimal_int(format_width) < 0) {
                            range_error("address width %s requested in option %s won't fit in a C int", delimit(format_width), delimit(arg));
                        }
                        ADDR_format_width = xstrdup(format_width);
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_ADDR_PREFIX:
                if (is_user_printable(optarg)) {
                    ADDR_prefix = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_ADDR_SUFFIX:
                if (is_user_printable(optarg)) {
                    ADDR_suffix = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BACKGROUND:
                if (regex_matched(&manager, optarg, "^[ \\t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \\t]*([:][ \\t]*(.*))?$")) {
                    attribute = regex_group(&manager, 1);
                    selector = (regex_group(&manager, 3) != NULL) ? regex_group(&manager, 4) : "0x(00-FF)";
                    lookup_key = xasprintf("BACKGROUND.%s", attribute);
                    if (lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE)) != NULL) {
                        free(lookup_key);
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "BYTE_BACKGROUND"));
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "TEXT_BACKGROUND"));
                    } else {
                        free(lookup_key);
                        user_error("background attribute %s in option %s is not recognized", delimit(attribute), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BYTE:
                if (regex_matched(&manager, optarg, "^[ \\t]*(binary|decimal|empty|hex|HEX|octal|xxd)[ \\t]*([:][ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*)?$")) {
                    style = regex_group(&manager, 1);
                    length = regex_group(&manager, 3);
                    if (strcmp(style, "binary") == 0) {
                        BYTE_output = "BINARY";
                    } else if (strcmp(style, "decimal") == 0) {
                        BYTE_output = "DECIMAL";
                    } else if (strcmp(style, "empty") == 0) {
                        BYTE_output = "EMPTY";
                    } else if (strcmp(style, "hex") == 0) {
                        BYTE_output = "HEX-LOWER";
                    } else if (strcmp(style, "HEX") == 0) {
                        BYTE_output = "HEX-UPPER";
                    } else if (strcmp(style, "octal") == 0) {
                        BYTE_output = "OCTAL";
                    } else if (strcmp(style, "xxd") == 0) {
                        BYTE_output = "XXD";
                    } else {
                        internal_error("option %s has not been completely implemented", delimit(arg));
                    }

                    if (length != NULL) {
                        parsed_int = parse_unsigned_int(length);
                        if (parsed_int < 0) {
                            range_error("record length requested in option %s won't fit in a C int", delimit(optarg));
                        }
                        DUMP_record_length = parsed_int;
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BYTE_BACKGROUND:
                if (regex_matched(&manager, optarg, "^[ \\t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \\t]*([:][ \\t]*(.*))?$")) {
                    attribute = regex_group(&manager, 1);
                    selector = (regex_group(&manager, 3) != NULL) ? regex_group(&manager, 4) : "0x(00-FF)";
                    lookup_key = xasprintf("BACKGROUND.%s", attribute);
                    if (lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE)) != NULL) {
                        free(lookup_key);
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "BYTE_BACKGROUND"));
                    } else {
                        free(lookup_key);
                        user_error("background attribute %s in option %s is not recognized", delimit(attribute), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BYTE_FOREGROUND:
                if (regex_matched(&manager, optarg, "^[ \\t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \\t]*([:][ \\t]*(.*))?$")) {
                    attribute = regex_group(&manager, 1);
                    selector = (regex_group(&manager, 3) != NULL) ? regex_group(&manager, 4) : "0x(00-FF)";
                    lookup_key = xasprintf("FOREGROUND.%s", attribute);
                    if (lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE)) != NULL) {
                        free(lookup_key);
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "BYTE_FOREGROUND"));
                    } else {
                        free(lookup_key);
                        user_error("foreground attribute %s in option %s is not recognized", delimit(attribute), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BYTE_PREFIX:
                if (is_user_printable(optarg)) {
                    BYTE_prefix = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BYTE_SEPARATOR:
                if (is_user_printable(optarg)) {
                    BYTE_separator = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_BYTE_SUFFIX:
                if (is_user_printable(optarg)) {
                    BYTE_suffix = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_COPYRIGHT:
                puts(PROGRAM_COPYRIGHT);
                exit(EXIT_SUCCESS);

            case OPT_DEBUG:
                cursor = optarg;
                while (true) {
                    comma = strchr(cursor, ',');
                    if (comma != NULL) {
                        raw_mode = xstrndup(cursor, (size_t)(comma - cursor));
                    } else {
                        raw_mode = xstrdup(cursor);
                    }
                    mode = trim_whitespace(raw_mode);
                    free(raw_mode);

                    if (strcmp(mode, "addresses") == 0) {
                        DEBUG_addresses = true;
                    } else if (strcmp(mode, "background") == 0) {
                        DEBUG_background = true;
                    } else if (strcmp(mode, "bytemap") == 0) {
                        DEBUG_bytemap = true;
                    } else if (strcmp(mode, "foreground") == 0) {
                        DEBUG_foreground = true;
                    } else if (strcmp(mode, "settings") == 0) {
                        DEBUG_settings = true;
                    } else if (strcmp(mode, "textmap") == 0) {
                        DEBUG_textmap = true;
                    } else if (strcmp(mode, "fields") == 0 || strcmp(mode, "strings") == 0) {
                        user_error("use --debug=settings instead of --debug=%s", mode);
                    } else if (mode[0] != '\0') {
                        user_error("debugging mode %s in option %s is not recognized", delimit(mode), delimit(arg));
                    }

                    free(mode);
                    if (comma == NULL) {
                        break;
                    }
                    cursor = comma + 1;
                }
                break;

            case OPT_FOREGROUND:
                if (regex_matched(&manager, optarg, "^[ \\t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \\t]*([:][ \\t]*(.*))?$")) {
                    attribute = regex_group(&manager, 1);
                    selector = (regex_group(&manager, 3) != NULL) ? regex_group(&manager, 4) : "0x(00-FF)";
                    lookup_key = xasprintf("FOREGROUND.%s", attribute);
                    if (lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE)) != NULL) {
                        free(lookup_key);
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "BYTE_FOREGROUND"));
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "TEXT_FOREGROUND"));
                    } else {
                        free(lookup_key);
                        user_error("foreground attribute %s in option %s is not recognized", delimit(attribute), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_HELP:
                help();
                exit(EXIT_SUCCESS);

            case OPT_LENGTH:
                if (regex_matched(&manager, optarg, "^[ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*$")) {
                    number = regex_group(&manager, 1);
                    parsed_int = parse_unsigned_int(number);
                    if (parsed_int < 0) {
                        range_error("record length %s requested in option %s won't fit in a C int", delimit(number), delimit(arg));
                    }
                    DUMP_record_length = parsed_int;
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_LENGTH_LIMIT:
                if (regex_matched(&manager, optarg, "^[ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*$")) {
                    number = regex_group(&manager, 1);
                    parsed_int = parse_unsigned_int(number);
                    if (parsed_int < 0) {
                        range_error("record length limit %s requested in option %s won't fit in a C int", delimit(number), delimit(arg));
                    }
                    DUMP_record_length_limit = parsed_int;
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_LICENSE:
                puts(PROGRAM_LICENSE);
                exit(EXIT_SUCCESS);

            case OPT_NARROW:
                DUMP_layout = "NARROW";
                break;

            case OPT_READ:
                if (regex_matched(&manager, optarg, "^[ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*$")) {
                    number = regex_group(&manager, 1);
                    parsed_int64 = parse_unsigned_int64(number);
                    if (parsed_int64 < 0) {
                        range_error("byte count %s requested in option %s won't fit in a 64-bit int", delimit(number), delimit(arg));
                    }
                    DUMP_input_read = parsed_int64;
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_SPACING:
                if (regex_matched(&manager, optarg, "^[ \\t]*(1|single|2|double|3|triple)[ \\t]*$")) {
                    spacing = regex_group(&manager, 1);
                    if (strcmp(spacing, "1") == 0 || strcmp(spacing, "single") == 0) {
                        DUMP_record_separator = "\n";
                    } else if (strcmp(spacing, "2") == 0 || strcmp(spacing, "double") == 0) {
                        DUMP_record_separator = "\n\n";
                    } else if (strcmp(spacing, "3") == 0 || strcmp(spacing, "triple") == 0) {
                        DUMP_record_separator = "\n\n\n";
                    } else {
                        internal_error("option %s has not been completely implemented", delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_START:
                if (regex_matched(&manager, optarg, "^[ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*([:][ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*)?$")) {
                    parsed_int64 = parse_unsigned_int64(regex_group(&manager, 1));
                    if (parsed_int64 >= 0) {
                        DUMP_input_start = parsed_int64;
                        if (regex_group(&manager, 3) != NULL) {
                            parsed_int64 = parse_unsigned_int64(regex_group(&manager, 3));
                            if (parsed_int64 < 0) {
                                range_error("address argument %s in option %s won't fit in a 64-bit int", delimit(regex_group(&manager, 3)), delimit(arg));
                            }
                            DUMP_output_start = parsed_int64;
                        } else {
                            DUMP_output_start = DUMP_input_start;
                        }
                    } else {
                        range_error("skip argument %s in option %s won't fit in a 64-bit int", delimit(regex_group(&manager, 1)), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_TEXT:
                if (regex_matched(&manager, optarg, "^[ \\t]*(ascii|caret|empty|escape|unicode|xxd)[ \\t]*([:][ \\t]*([1-9][0-9]*|0[xX][0-9a-fA-F]+|0[0-7]*)[ \\t]*)?$")) {
                    style = regex_group(&manager, 1);
                    length = regex_group(&manager, 3);
                    if (strcmp(style, "ascii") == 0) {
                        TEXT_output = "ASCII";
                    } else if (strcmp(style, "caret") == 0) {
                        TEXT_output = "CARET";
                    } else if (strcmp(style, "empty") == 0) {
                        TEXT_output = "EMPTY";
                    } else if (strcmp(style, "escape") == 0) {
                        TEXT_output = "CARET_ESCAPE";
                    } else if (strcmp(style, "unicode") == 0) {
                        TEXT_output = "UNICODE";
                    } else if (strcmp(style, "xxd") == 0) {
                        TEXT_output = "XXD";
                    } else {
                        internal_error("option %s has not been completely implemented", delimit(arg));
                    }

                    if (length != NULL) {
                        parsed_int = parse_unsigned_int(length);
                        if (parsed_int < 0) {
                            range_error("record length requested in option %s won't fit in a C int", delimit(optarg));
                        }
                        DUMP_record_length = parsed_int;
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_TEXT_BACKGROUND:
                if (regex_matched(&manager, optarg, "^[ \\t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \\t]*([:][ \\t]*(.*))?$")) {
                    attribute = regex_group(&manager, 1);
                    selector = (regex_group(&manager, 3) != NULL) ? regex_group(&manager, 4) : "0x(00-FF)";
                    lookup_key = xasprintf("BACKGROUND.%s", attribute);
                    if (lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE)) != NULL) {
                        free(lookup_key);
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "TEXT_BACKGROUND"));
                    } else {
                        free(lookup_key);
                        user_error("background attribute %s in option %s is not recognized", delimit(attribute), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_TEXT_FOREGROUND:
                if (regex_matched(&manager, optarg, "^[ \\t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \\t]*([:][ \\t]*(.*))?$")) {
                    attribute = regex_group(&manager, 1);
                    selector = (regex_group(&manager, 3) != NULL) ? regex_group(&manager, 4) : "0x(00-FF)";
                    lookup_key = xasprintf("FOREGROUND.%s", attribute);
                    if (lookup_string(lookup_key, ANSI_ESCAPE, ARRAY_SIZE(ANSI_ESCAPE)) != NULL) {
                        free(lookup_key);
                        byte_selector(attribute, selector, attribute_tables_get(&attribute_tables, "TEXT_FOREGROUND"));
                    } else {
                        free(lookup_key);
                        user_error("foreground attribute %s in option %s is not recognized", delimit(attribute), delimit(arg));
                    }
                } else {
                    user_error("argument %s in option %s is not recognized", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_TEXT_PREFIX:
                if (is_user_printable(optarg)) {
                    TEXT_prefix = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_TEXT_SUFFIX:
                if (is_user_printable(optarg)) {
                    TEXT_suffix = xstrdup(optarg);
                } else {
                    user_error("argument %s in option %s contains unprintable characters", delimit(optarg), delimit(arg));
                }
                break;

            case OPT_VERSION:
                puts(PROGRAM_VERSION);
                exit(EXIT_SUCCESS);

            case OPT_WIDE:
                DUMP_layout = "WIDE";
                break;

            case OPT_STDIN:
                done = true;
                break;

            case OPT_END_OPTIONS:
                done = true;
                next++;
                break;

            default:
                done = true;
                if (target[0] == '-') {
                    user_error("invalid option %s", delimit(arg));
                }
                break;
        }

        free(optarg);
        free(target);

        if (done) {
            break;
        }
    }

    arguments_consumed = next;
    regex_free(&manager);
}


static void
setup(int argc, char **argv) {

    //
    // Performs pre-option initialization: records the invoked program basename
    // for diagnostics and --debug=settings, initializes locale/iconv support,
    // and registers the four lazy color attribute tables.
    //

    if (argc > 0 && argv != NULL && argv[0] != NULL) {
        PROGRAM_NAME = path_basename(argv[0]);
        set_program_name(PROGRAM_NAME);
        PROGRAM_USAGE = xasprintf("Usage: %s [OPTIONS] [FILE|-]", PROGRAM_NAME);
    }

    init_user_locale();
    attribute_tables_init(&attribute_tables, ATTRIBUTE_TABLE_KEYS, ARRAY_SIZE(ATTRIBUTE_TABLE_KEYS));
}

