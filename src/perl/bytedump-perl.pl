#!/usr/bin/perl
#
# Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)
# SPDX-License-Identifier: MIT
#
# A procedural, single-file Perl implementation of the bytedump program modeled
# closely on the Bash, Java, and Python versions in this repository. Like the
# Java and Python versions, it generates dumps directly without relying on xxd
# or any other external program.
#
# A few Perl-specific implementation notes:
#
#   - Top-level configuration variables are declared with "our" so that
#     debug("settings") can inspect them via the %main:: symbol table, mirroring
#     the reflection approach used in the Java and Python versions.
#
#   - Runtime locale encoding is determined via POSIX::setlocale() and
#     I18N::Langinfo::langinfo(CODESET), and Encode::encode()/decode() are used
#     to check whether characters can be represented in the user's locale.
#
#   - Regular expression matching is routed through a small matched() helper
#     that populates @cached_groups using 0-based indexing (group 0 is the full
#     match), keeping regex handling structurally parallel across languages.
#
#   - Dump loops read raw bytes and use unpack("C*", ...) with array slices into
#     the precomputed $byte_map and $text_map tables for fast record assembly.
#
# Source Guide:
#
#   Script Variables  - Program metadata, dump/field/debug settings, text maps,
#                       ANSI escape sequences, and runtime state.
#   Script Functions  - Core workflow: setup, options, initialize, debug,
#                       arguments, byte_selector, and the dump_* routines.
#   Helper Functions  - Encoding, formatting, regex matching, and error helpers.
#   Main Entry Point  - Top-level execution sequence.
#   __DATA__          - Embedded --help documentation.
#

use strict;
use warnings;

use Encode qw(decode encode FB_CROAK LEAVE_SRC);
use File::Basename qw(basename);
use I18N::Langinfo qw(langinfo CODESET);
use POSIX qw(setlocale LC_ALL);

###################################
#
# Script Variables
#
###################################

#
# Program information.
#

our $PROGRAM_VERSION = "0.1";
our $PROGRAM_DESCRIPTION = "Perl reproduction of the bytedump program";
our $PROGRAM_COPYRIGHT = "Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)";
our $PROGRAM_LICENSE = "SPDX-License-Identifier: MIT";
our $PROGRAM_NAME = basename($0);
our $PROGRAM_USAGE = "Usage: " . $PROGRAM_NAME . " [OPTIONS] [FILE|-]";

#
# Overall dump settings.
#

our $DUMP_field_flags = 0;
our $DUMP_input_read = 0;
our $DUMP_input_maxbuf = 0xFFFF;
our $DUMP_input_start = 0;
our $DUMP_layout = "WIDE";
our $DUMP_layout_default = "WIDE";
our $DUMP_output_start = 0;
our $DUMP_record_length = 16;
our $DUMP_record_length_limit = 4096;
our $DUMP_record_separator = "\n";
our $DUMP_unexpanded_char = "?";

#
# Values associated with the ADDR, BYTE, and TEXT fields in our dump.
#

our $ADDR_output = "HEX-LOWER";
our $ADDR_digits = 0;
our $ADDR_field_flag = 0x01;
our $ADDR_field_separator = " ";
our $ADDR_field_separator_size = 1;
our $ADDR_format = "";
our $ADDR_format_width = "";
our $ADDR_format_width_default = "6";
our $ADDR_format_width_default_xxd = "08";
our $ADDR_format_width_limit = 0;
our $ADDR_padding = " ";
our $ADDR_prefix = "";
our $ADDR_prefix_size = 0;
our $ADDR_radix = -1;
our $ADDR_suffix = ":";
our $ADDR_suffix_size = 1;

our $BYTE_output = "HEX-LOWER";
our $BYTE_digits_per_octet = -1;
our $BYTE_field_flag = 0x02;
our $BYTE_field_separator = "  ";
our $BYTE_field_width = 0;
our $BYTE_indent = "";
our $BYTE_map = "";
our $BYTE_prefix = "";
our $BYTE_prefix_size = 0;
our $BYTE_separator = " ";
our $BYTE_separator_size = 1;
our $BYTE_suffix = "";
our $BYTE_suffix_size = 0;

our $TEXT_output = "ASCII";
our $TEXT_chars_per_octet = -1;
our $TEXT_field_flag = 0x04;
our $TEXT_indent = "";
our $TEXT_map = "";
our $TEXT_prefix = "";
our $TEXT_prefix_size = 0;
our $TEXT_separator = "";
our $TEXT_separator_size = 0;
our $TEXT_suffix = "";
our $TEXT_suffix_size = 0;
our $TEXT_unexpanded_string = "";

#
# Debugging keys that can be changed by command line options.
#

our $DEBUG_background = 0;
our $DEBUG_bytemap = 0;
our $DEBUG_foreground = 0;
our $DEBUG_settings = 0;
our $DEBUG_textmap = 0;
our $DEBUG_settings_prefixes = "DUMP ADDR BYTE TEXT DEBUG PROGRAM";

#
# The ASCII_TEXT_MAP mapping array is designed to reproduce the ASCII text output
# that xxd (and other similar programs) generate. Unprintable ASCII characters and
# all bytes with their top bit set are represented by a period in the TEXT field.
#
# Literal "\\uXXXX" strings are expanded at runtime in initialize4_maps() so that
# code points that can't be encoded in the user's locale can be replaced with the
# appropriate unexpanded marker ("?" or "??").
#

my @ASCII_TEXT_MAP = (
    #
    # Basic Latin Block (ASCII)
    #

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

    #
    # Latin-1 Supplement Block
    #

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
       ".",        ".",        ".",        ".",        ".",        ".",        ".",        ".",
);

#
# The UNICODE_TEXT_MAP mapping array is a modified version of the ASCII mapping
# array that expands the collection of bytes displayed by unique single character
# strings to the printable characters in Unicode's Latin-1 Supplement Block. All
# control characters are displayed using the string ".", exactly the way they're
# handled in the ASCII_TEXT_MAP mapping array.
#

my @UNICODE_TEXT_MAP = (
    #
    # Basic Latin Block (ASCII)
    #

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

    #
    # Latin-1 Supplement Block
    #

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
    "\\u00F8",  "\\u00F9",  "\\u00FA",  "\\u00FB",  "\\u00FC",  "\\u00FD",  "\\u00FE",  "\\u00FF",
);

#
# The CARET_TEXT_MAP mapping array maps bytes into printable two character strings
# that can be used in the TEXT field display. The two character strings assigned to
# bytes that are Unicode C0 and C1 control codes (and DEL) start with a caret (^)
# and end with a printable character that's selected using:
#
#       Unicode C0 and DEL: (byte + 0x40) % 0x80
#               Unicode C1: (byte + 0x40) % 0x80 + 0x80
#
# The rest of the bytes in the array are printable and the string assigned to each
# one starts with a space and ends with the Unicode character that represents that
# byte. The extension of "caret notation" beyond the ASCII block seems reasonable,
# but as far as I know it's just my own convention.
#

my @CARET_TEXT_MAP = (
    #
    # Basic Latin Block (ASCII)
    #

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

    #
    # Latin-1 Supplement Block
    #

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
    " \\u00F8",  " \\u00F9",  " \\u00FA",  " \\u00FB",  " \\u00FC",  " \\u00FD",  " \\u00FE",  " \\u00FF",
);

#
# The CARET_ESCAPE_TEXT_MAP mapping array is a slightly modified version of the
# CARET_TEXT_MAP array that uses C-style escape sequences, when they're defined,
# to represent control characters. The remaining control characters are displayed
# using the caret notation that's already been described.
#

my @CARET_ESCAPE_TEXT_MAP = (
    #
    # Basic Latin Block (ASCII)
    #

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

    #
    # Latin-1 Supplement Block
    #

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
    " \\u00F8",  " \\u00F9",  " \\u00FA",  " \\u00FB",  " \\u00FC",  " \\u00FD",  " \\u00FE",  " \\u00FF",
);

#
# Lookup table mapping TEXT_map names to their array references.
#

my %TEXT_MAPS = (
    "ASCII_TEXT_MAP" => \@ASCII_TEXT_MAP,
    "UNICODE_TEXT_MAP" => \@UNICODE_TEXT_MAP,
    "CARET_TEXT_MAP" => \@CARET_TEXT_MAP,
    "CARET_ESCAPE_TEXT_MAP" => \@CARET_ESCAPE_TEXT_MAP,
);

#
# References to the active BYTE and TEXT field mapping arrays (set during
# initialization).
#

my $byte_map = undef;
my $text_map = undef;

#
# Values stored in the ANSI_ESCAPE hash are the ANSI escape sequences used to
# selectively change the foreground and background attributes (think colors) of
# character strings displayed in the BYTE and TEXT fields.
#

my %ANSI_ESCAPE = (
    #
    # Foreground color escape sequences.
    #

    "FOREGROUND.black" => "\e[30m",
    "FOREGROUND.red" => "\e[31m",
    "FOREGROUND.green" => "\e[32m",
    "FOREGROUND.yellow" => "\e[33m",
    "FOREGROUND.blue" => "\e[34m",
    "FOREGROUND.magenta" => "\e[35m",
    "FOREGROUND.cyan" => "\e[36m",
    "FOREGROUND.white" => "\e[37m",

    "FOREGROUND.alt-black" => "\e[90m",
    "FOREGROUND.alt-red" => "\e[91m",
    "FOREGROUND.alt-green" => "\e[92m",
    "FOREGROUND.alt-yellow" => "\e[93m",
    "FOREGROUND.alt-blue" => "\e[94m",
    "FOREGROUND.alt-magenta" => "\e[95m",
    "FOREGROUND.alt-cyan" => "\e[96m",
    "FOREGROUND.alt-white" => "\e[97m",

    "FOREGROUND.bright-black" => "\e[1;30m",
    "FOREGROUND.bright-red" => "\e[1;31m",
    "FOREGROUND.bright-green" => "\e[1;32m",
    "FOREGROUND.bright-yellow" => "\e[1;33m",
    "FOREGROUND.bright-blue" => "\e[1;34m",
    "FOREGROUND.bright-magenta" => "\e[1;35m",
    "FOREGROUND.bright-cyan" => "\e[1;36m",
    "FOREGROUND.bright-white" => "\e[1;37m",

    #
    # Blinking foreground color escape sequences.
    #

    "FOREGROUND.blink-black" => "\e[5;30m",
    "FOREGROUND.blink-red" => "\e[5;31m",
    "FOREGROUND.blink-green" => "\e[5;32m",
    "FOREGROUND.blink-yellow" => "\e[5;33m",
    "FOREGROUND.blink-blue" => "\e[5;34m",
    "FOREGROUND.blink-magenta" => "\e[5;35m",
    "FOREGROUND.blink-cyan" => "\e[5;36m",
    "FOREGROUND.blink-white" => "\e[5;37m",

    "FOREGROUND.blink-alt-black" => "\e[5;90m",
    "FOREGROUND.blink-alt-red" => "\e[5;91m",
    "FOREGROUND.blink-alt-green" => "\e[5;92m",
    "FOREGROUND.blink-alt-yellow" => "\e[5;93m",
    "FOREGROUND.blink-alt-blue" => "\e[5;94m",
    "FOREGROUND.blink-alt-magenta" => "\e[5;95m",
    "FOREGROUND.blink-alt-cyan" => "\e[5;96m",
    "FOREGROUND.blink-alt-white" => "\e[5;97m",

    "FOREGROUND.blink-bright-black" => "\e[5;1;30m",
    "FOREGROUND.blink-bright-red" => "\e[5;1;31m",
    "FOREGROUND.blink-bright-green" => "\e[5;1;32m",
    "FOREGROUND.blink-bright-yellow" => "\e[5;1;33m",
    "FOREGROUND.blink-bright-blue" => "\e[5;1;34m",
    "FOREGROUND.blink-bright-magenta" => "\e[5;1;35m",
    "FOREGROUND.blink-bright-cyan" => "\e[5;1;36m",
    "FOREGROUND.blink-bright-white" => "\e[5;1;37m",

    "FOREGROUND.reset" => "",

    #
    # Background color escape sequences - background blinking isn't possible.
    #

    "BACKGROUND.black" => "\e[40m",
    "BACKGROUND.red" => "\e[41m",
    "BACKGROUND.green" => "\e[42m",
    "BACKGROUND.yellow" => "\e[43m",
    "BACKGROUND.blue" => "\e[44m",
    "BACKGROUND.magenta" => "\e[45m",
    "BACKGROUND.cyan" => "\e[46m",
    "BACKGROUND.white" => "\e[47m",

    "BACKGROUND.alt-black" => "\e[100m",
    "BACKGROUND.alt-red" => "\e[101m",
    "BACKGROUND.alt-green" => "\e[102m",
    "BACKGROUND.alt-yellow" => "\e[103m",
    "BACKGROUND.alt-blue" => "\e[104m",
    "BACKGROUND.alt-magenta" => "\e[105m",
    "BACKGROUND.alt-cyan" => "\e[106m",
    "BACKGROUND.alt-white" => "\e[107m",

    "BACKGROUND.bright-black" => "\e[1;40m",
    "BACKGROUND.bright-red" => "\e[1;41m",
    "BACKGROUND.bright-green" => "\e[1;42m",
    "BACKGROUND.bright-yellow" => "\e[1;43m",
    "BACKGROUND.bright-blue" => "\e[1;44m",
    "BACKGROUND.bright-magenta" => "\e[1;45m",
    "BACKGROUND.bright-cyan" => "\e[1;46m",
    "BACKGROUND.bright-white" => "\e[1;47m",

    "BACKGROUND.reset" => "",

    #
    # Reset all escape sequences.
    #

    "RESET.attributes" => "\e[0m",
);

#
# Attribute tables (allocated lazily on first color option) and runtime state.
#

my %ATTRIBUTE_TABLES = (
    "BYTE_BACKGROUND" => undef,
    "BYTE_FOREGROUND" => undef,
    "TEXT_BACKGROUND" => undef,
    "TEXT_FOREGROUND" => undef,
);

my $arguments_consumed = 0;
my @cached_groups = ();
my $user_encoding = "UTF-8";

###################################
#
# Script Functions
#
###################################

sub arguments {
    my $arg;
    my @args;
    my $input_handle;

    #
    # Validates the remaining non-option command line arguments (at most one
    # readable, non-directory file or "-" for standard input) and hands the
    # raw input stream to dump_stream().
    #

    @args = @_;

    if (scalar(@args) <= 1) {
        $arg = (scalar(@args) > 0) ? $args[0] : "-";
        if ($arg eq "-" || -r $arg) {
            if ($arg eq "-" || !-d $arg) {
                if ($arg ne "-") {
                    if (open($input_handle, "<:raw", $arg)) {
                        dump_stream($input_handle, \*STDOUT);
                        close($input_handle);
                    } else {
                        user_error("problem opening input file", $arg);
                    }
                } else {
                    binmode(STDIN, ":raw");
                    dump_stream(\*STDIN, \*STDOUT);
                }
            } else {
                user_error("argument", delimit($arg), "is a directory");
            }
        } else {
            user_error("argument", delimit($arg), "isn't a readable file");
        }
    } else {
        user_error("too many non-option command line arguments:", delimit(\@args));
    }
}

sub byte_selector {
    my $attribute;
    my $base;
    my $body;
    my @chars;
    my $code;
    my $count;
    my $decoded_body;
    my $first;
    my $index;
    my $joined_chars;
    my $last;
    my $name;
    my $output;
    my $prefix;
    my $suffix;
    my $tail;
    my $tokens;
    my $tokens_start;

    #
    # Parses a byte selector string (integers, integer ranges, POSIX/custom
    # character classes, and Rust-style raw strings) and assigns $attribute
    # to every selected byte index in the 256-entry $output array reference.
    #

    ($attribute, $tokens, $output) = @_;
    $base = 0;

    #
    # First check for the optional base prefix: 0x(...), 0(...), or (...).
    #

    if (matched($tokens, '^[ \t]*(0[xX]?)?[(](.*)[)][ \t]*$')) {
        $prefix = $cached_groups[1];
        $tokens = $cached_groups[2];

        if (!defined($prefix)) {
            $base = 10;
        } elsif (lc($prefix) eq "0x") {
            $base = 16;
        } elsif ($prefix eq "0") {
            $base = 8;
        } else {
            internal_error("selector base prefix", delimit($prefix), "has not been implemented");
        }
    }

    while (matched($tokens, '^[ \t]*([^ \t].*)')) {
        $tokens = $cached_groups[1];
        $tokens_start = $tokens;

        if (matched($tokens, '^(0[xX]?)?[0-9a-fA-F]')) {
            $first = 0;
            $last = -1;

            if ($base > 0) {
                if ($base == 16) {
                    if (matched($tokens, '^(([0-9a-fA-F]+)([-]([0-9a-fA-F]+))?)([ \t]+|$)')) {
                        $first = hex($cached_groups[2]);
                        $last = defined($cached_groups[4]) ? hex($cached_groups[4]) : $first;
                        $tokens = substr($tokens, length($cached_groups[0]));
                    } else {
                        user_error("problem extracting a hex integer from", delimit($tokens_start));
                    }
                } elsif ($base == 8) {
                    if (matched($tokens, '^(([0-7]+)([-]([0-7]+))?)([ \t]+|$)')) {
                        $first = oct($cached_groups[2]);
                        $last = defined($cached_groups[4]) ? oct($cached_groups[4]) : $first;
                        $tokens = substr($tokens, length($cached_groups[0]));
                    } else {
                        user_error("problem extracting an octal integer from", delimit($tokens_start));
                    }
                } elsif ($base == 10) {
                    if (matched($tokens, '^(([1-9][0-9]*)([-]([1-9][0-9]*))?)([ \t]+|$)')) {
                        $first = int($cached_groups[2]);
                        $last = defined($cached_groups[4]) ? int($cached_groups[4]) : $first;
                        $tokens = substr($tokens, length($cached_groups[0]));
                    } else {
                        user_error("problem extracting a decimal integer from", delimit($tokens_start));
                    }
                } else {
                    internal_error("base", delimit($base), "has not been implemented");
                }
            } else {
                if (matched($tokens, '^(0[xX]([0-9a-fA-F]+)([-]0[xX]([0-9a-fA-F]+))?)([ \t]+|$)')) {
                    $first = hex($cached_groups[2]);
                    $last = defined($cached_groups[4]) ? hex($cached_groups[4]) : $first;
                    $tokens = substr($tokens, length($cached_groups[0]));
                } elsif (matched($tokens, '^((0[0-7]*)([-](0[0-7]*))?)([ \t]+|$)')) {
                    $first = oct($cached_groups[2]);
                    $last = defined($cached_groups[4]) ? oct($cached_groups[4]) : $first;
                    $tokens = substr($tokens, length($cached_groups[0]));
                } elsif (matched($tokens, '^(([1-9][0-9]*)([-]([1-9][0-9]*))?)([ \t]+|$)')) {
                    $first = int($cached_groups[2]);
                    $last = defined($cached_groups[4]) ? int($cached_groups[4]) : $first;
                    $tokens = substr($tokens, length($cached_groups[0]));
                } else {
                    user_error("problem extracting an integer from", delimit($tokens_start));
                }
            }

            if ($first <= $last && $first < 256) {
                $last = 255 if $last > 255;
                for ($index = $first; $index <= $last; $index++) {
                    $output->[$index] = $attribute;
                }
            }
        } elsif (matched($tokens, '^\[:')) {
            if (matched($tokens, '^\[:([a-zA-Z0-9]+):\]([ \t]+|$)')) {
                $name = $cached_groups[1];
                $tokens = substr($tokens, length($cached_groups[0]));

                #
                # POSIX character class names - these hex mappings were generated
                # by debugging code in the Java bytedump implementation.
                #
                if ($name eq "alnum") {
                    byte_selector($attribute, "0x(30-39 41-5A 61-7A AA B5 BA C0-D6 D8-F6 F8-FF)", $output);
                } elsif ($name eq "alpha") {
                    byte_selector($attribute, "0x(41-5A 61-7A AA B5 BA C0-D6 D8-F6 F8-FF)", $output);
                } elsif ($name eq "blank") {
                    byte_selector($attribute, "0x(09 20 A0)", $output);
                } elsif ($name eq "cntrl") {
                    byte_selector($attribute, "0x(00-1F 7F-9F)", $output);
                } elsif ($name eq "digit") {
                    byte_selector($attribute, "0x(30-39)", $output);
                } elsif ($name eq "graph") {
                    byte_selector($attribute, "0x(21-7E A1-FF)", $output);
                } elsif ($name eq "lower") {
                    byte_selector($attribute, "0x(61-7A AA B5 BA DF-F6 F8-FF)", $output);
                } elsif ($name eq "print") {
                    byte_selector($attribute, "0x(20-7E A0-FF)", $output);
                } elsif ($name eq "punct") {
                    byte_selector($attribute, "0x(21-23 25-2A 2C-2F 3A-3B 3F-40 5B-5D 5F 7B 7D A1 A7 AB B6-B7 BB BF)", $output);
                } elsif ($name eq "space") {
                    byte_selector($attribute, "0x(09-0D 20 85 A0)", $output);
                } elsif ($name eq "upper") {
                    byte_selector($attribute, "0x(41-5A C0-D6 D8-DE)", $output);
                } elsif ($name eq "xdigit") {
                    byte_selector($attribute, "0x(30-39 41-46 61-66)", $output);
                } elsif ($name eq "ascii") {
                    byte_selector($attribute, "0x(00-7F)", $output);
                } elsif ($name eq "latin1") {
                    byte_selector($attribute, "0x(80-FF)", $output);
                } elsif ($name eq "all") {
                    byte_selector($attribute, "0x(00-FF)", $output);
                } else {
                    user_error(delimit($name), "is not the name of an implemented character class");
                }
            } else {
                user_error("problem extracting a character class from", delimit($tokens_start));
            }
        } elsif (matched($tokens, '^(r([#]*)("|\'))')) {
            $prefix = $cached_groups[1];
            $suffix = $cached_groups[3] . $cached_groups[2];
            $tokens = substr($tokens, length($prefix));

            #
            # Use quotemeta() rather than \Q...\E because the pattern is built
            # dynamically as a runtime string before being passed to matched().
            #
            if (matched($tokens, quotemeta($suffix) . '(.*)')) {
                $tail = $cached_groups[1];
                if (matched($tail, '^([ \t]|$)')) {
                    $body = substr($tokens, 0, length($tokens) - (length($suffix) + length($tail)));
                    $tokens = $tail;

                    eval {
                        $decoded_body = decode($user_encoding, $body, FB_CROAK | LEAVE_SRC);
                    };
                    if ($@) {
                        $decoded_body = $body;
                    }

                    @chars = (undef) x 256;
                    $count = 0;
                    for ($index = 0; $index < length($decoded_body); $index++) {
                        $code = ord(substr($decoded_body, $index, 1));
                        if ($code < 256) {
                            $count++ if !defined($chars[$code]);
                            $chars[$code] = sprintf("%02X", $code);
                        }
                    }

                    if ($count > 0) {
                        $joined_chars = join(" ", grep { defined($_) } @chars);
                        byte_selector($attribute, "0x(" . $joined_chars . ")", $output);
                    }
                } else {
                    user_error("all tokens must be space separated in byte selector", delimit($tokens_start));
                }
            } else {
                user_error("can't find raw string suffix", delimit($suffix), "in byte selector", delimit($tokens_start));
            }
        } else {
            user_error("no valid token found at the start of byte selector", delimit($tokens_start));
        }
    }
}

sub debug {
    my $arg;
    my @args;
    my @buffer;
    my $col;
    my %consumed;
    my $key;
    my @matched;
    my $prefix;
    my $row;
    my $scalar_ref;
    my $tag;
    my $value;

    #
    # Prints requested debugging diagnostics to STDERR in a fixed order
    # independent of the order in which --debug options appeared on the
    # command line.
    #

    @args = @_;
    if (scalar(@args) == 0) {
        @args = ("foreground", "background", "bytemap", "textmap", "settings");
    }

    for $arg (@args) {
        if ($arg eq "background") {
            if ($DEBUG_background) {
                dump_attribute_table("BYTE_BACKGROUND", "[Debug] ");
                dump_attribute_table("TEXT_BACKGROUND", "[Debug] ");
            }
        } elsif ($arg eq "bytemap") {
            if ($DEBUG_bytemap) {
                if (defined($byte_map)) {
                    printf STDERR "[Debug] byte_map[%d]:\n", scalar(@{$byte_map});
                    for ($row = 0; $row < 16; $row++) {
                        $prefix = "[Debug]    ";
                        for ($col = 0; $col < 16; $col++) {
                            printf STDERR "%s%s", $prefix, $byte_map->[16 * $row + $col];
                            $prefix = " ";
                        }
                        print STDERR "\n";
                    }
                    print STDERR "\n";
                }
            }
        } elsif ($arg eq "foreground") {
            if ($DEBUG_foreground) {
                dump_attribute_table("BYTE_FOREGROUND", "[Debug] ");
                dump_attribute_table("TEXT_FOREGROUND", "[Debug] ");
            }
        } elsif ($arg eq "settings") {
            if ($DEBUG_settings) {
                #
                # Walk %main:: for package scalars ("our" variables) matching
                # each prefix in $DEBUG_settings_prefixes.
                #
                @buffer = ();
                %consumed = ();
                for $prefix (split(/ /, $DEBUG_settings_prefixes)) {
                    @matched = ();
                    for $key (keys %main::) {
                        if (!exists($consumed{$key}) && index($key, $prefix . "_") == 0) {
                            $scalar_ref = *{$main::{$key}}{SCALAR};
                            if (defined($scalar_ref)) {
                                push(@matched, $key);
                                $consumed{$key} = ${$scalar_ref};
                            }
                        }
                    }

                    if (scalar(@matched) > 0) {
                        for $key (sort @matched) {
                            $tag = "  ";
                            $value = $consumed{$key};
                            if (!defined($value)) {
                                push(@buffer, sprintf("[Debug] %s %s=undef\n", $tag, $key));
                            } else {
                                push(@buffer, sprintf("[Debug] %s %s=%s\n", $tag, $key, delimit($value)));
                            }
                        }
                        push(@buffer, "[Debug]\n");
                    }
                }
                printf STDERR "[Debug] Settings[%d]:\n", scalar(keys %consumed);
                print STDERR join("", @buffer);
                print STDERR "\n";
            }
        } elsif ($arg eq "textmap") {
            if ($DEBUG_textmap) {
                if (defined($text_map)) {
                    printf STDERR "[Debug] text_map[%d]:\n", scalar(@{$text_map});
                    for ($row = 0; $row < 16; $row++) {
                        $prefix = "[Debug]    ";
                        for ($col = 0; $col < 16; $col++) {
                            printf STDERR "%s%s", $prefix, $text_map->[16 * $row + $col];
                            $prefix = " ";
                        }
                        print STDERR "\n";
                    }
                    print STDERR "\n";
                }
            }
        }
    }
}

sub dump_all {
    my $addr_enabled;
    my $addr_format;
    my $addr_prefix;
    my $addr_suffix;
    my $address;
    my $bmap;
    my $buffer;
    my $byte_enabled;
    my $byte_pad_width;
    my $byte_prefix;
    my $byte_separator;
    my $byte_suffix;
    my @bytes;
    my $bytes_read;
    my $chunk;
    my $input_handle;
    my $input_read;
    my $line;
    my $need;
    my $output_handle;
    my $record_length;
    my $record_separator;
    my $remaining;
    my $text_enabled;
    my $text_prefix;
    my $text_separator;
    my $text_suffix;
    my $tmap;
    my $to_read;
    my $total_read;

    #
    # General-purpose record dumper for fixed-length records ($DUMP_record_length > 0).
    # Handles both WIDE and NARROW layouts uniformly because initialize3_layout()
    # folds all NARROW spacing and newline adjustments into the field separators,
    # prefixes, and indents.
    #

    ($input_handle, $output_handle) = @_;

    $addr_enabled = ($DUMP_field_flags & $ADDR_field_flag) != 0;
    $addr_format = $ADDR_format;
    $addr_prefix = $ADDR_prefix;
    $addr_suffix = $ADDR_suffix . $ADDR_field_separator;
    $address = $DUMP_output_start;
    $bmap = $byte_map;
    $byte_enabled = ($DUMP_field_flags & $BYTE_field_flag) != 0;
    $byte_pad_width = ($byte_enabled && $BYTE_field_width > 0) ? ($BYTE_digits_per_octet + $BYTE_separator_size) : 0;
    $byte_prefix = $BYTE_indent . $BYTE_prefix;
    $byte_separator = $BYTE_separator;
    $byte_suffix = $BYTE_suffix . $BYTE_field_separator;
    $input_read = $DUMP_input_read;
    $record_length = $DUMP_record_length;
    $record_separator = $DUMP_record_separator;
    $remaining = $input_read;
    $text_enabled = ($DUMP_field_flags & $TEXT_field_flag) != 0;
    $text_prefix = $TEXT_indent . $TEXT_prefix;
    $text_separator = $TEXT_separator;
    $text_suffix = $TEXT_suffix;
    $tmap = $text_map;

    while (1) {
        if ($input_read > 0) {
            last if $remaining <= 0;
            $to_read = ($remaining < $record_length) ? $remaining : $record_length;
        } else {
            $to_read = $record_length;
        }

        $buffer = "";
        $total_read = 0;
        while ($total_read < $to_read) {
            $need = $to_read - $total_read;
            $bytes_read = read($input_handle, $chunk, $need);
            if (!defined($bytes_read)) {
                user_error("problem reading input:", $!);
            }
            last if $bytes_read == 0;
            $buffer .= $chunk;
            $total_read += $bytes_read;
        }

        last if $total_read == 0;
        $remaining -= $total_read if $input_read > 0;

        @bytes = unpack("C*", $buffer);
        $line = "";

        if ($addr_enabled) {
            $line .= $addr_prefix . sprintf($addr_format, $address) . $addr_suffix;
        }

        if ($byte_enabled) {
            $line .= $byte_prefix . join($byte_separator, @{$bmap}[@bytes]);
            if ($total_read < $record_length && $byte_pad_width > 0) {
                $line .= " " x (($record_length - $total_read) * $byte_pad_width);
            }
            $line .= $byte_suffix;
        }

        if ($text_enabled) {
            $line .= $text_prefix . join($text_separator, @{$tmap}[@bytes]) . $text_suffix;
        }

        $line .= $record_separator;
        print {$output_handle} $line;
        $address += $total_read;
    }
}

sub dump_all_single_record {
    my $addr_enabled;
    my $addr_format;
    my $addr_prefix;
    my $addr_suffix;
    my $address;
    my $bmap;
    my $buffer;
    my $byte_enabled;
    my $byte_prefix;
    my $byte_separator;
    my $byte_suffix;
    my @bytes;
    my $bytes_read;
    my $chunk;
    my $input_handle;
    my $input_maxbuf;
    my $input_read;
    my $line;
    my $output_handle;
    my $record_separator;
    my $remaining;
    my $text_enabled;
    my $text_prefix;
    my $text_separator;
    my $text_suffix;
    my $tmap;
    my $to_read;

    #
    # Handles --length=0 when multiple fields are enabled by reading the entire
    # requested input into memory and emitting it as a single record.
    #

    ($input_handle, $output_handle) = @_;

    $addr_enabled = ($DUMP_field_flags & $ADDR_field_flag) != 0;
    $addr_format = $ADDR_format;
    $addr_prefix = $ADDR_prefix;
    $addr_suffix = $ADDR_suffix . $ADDR_field_separator;
    $address = $DUMP_output_start;
    $bmap = $byte_map;
    $byte_enabled = ($DUMP_field_flags & $BYTE_field_flag) != 0;
    $byte_prefix = $BYTE_indent . $BYTE_prefix;
    $byte_separator = $BYTE_separator;
    $byte_suffix = $BYTE_suffix . $BYTE_field_separator;
    $input_maxbuf = $DUMP_input_maxbuf;
    $input_read = $DUMP_input_read;
    $record_separator = $DUMP_record_separator;
    $remaining = $input_read;
    $text_enabled = ($DUMP_field_flags & $TEXT_field_flag) != 0;
    $text_prefix = $TEXT_indent . $TEXT_prefix;
    $text_separator = $TEXT_separator;
    $text_suffix = $TEXT_suffix;
    $tmap = $text_map;

    $buffer = "";
    while (1) {
        if ($input_read > 0) {
            last if $remaining <= 0;
            $to_read = ($remaining < $input_maxbuf) ? $remaining : $input_maxbuf;
        } else {
            $to_read = $input_maxbuf;
        }

        $bytes_read = read($input_handle, $chunk, $to_read);
        if (!defined($bytes_read)) {
            user_error("problem reading input:", $!);
        }
        last if $bytes_read == 0;

        $buffer .= $chunk;
        $remaining -= $bytes_read if $input_read > 0;
    }

    if (length($buffer) > 0) {
        @bytes = unpack("C*", $buffer);
        $line = "";

        if ($addr_enabled) {
            $line .= $addr_prefix . sprintf($addr_format, $address) . $addr_suffix;
        }

        if ($byte_enabled) {
            $line .= $byte_prefix . join($byte_separator, @{$bmap}[@bytes]) . $byte_suffix;
        }

        if ($text_enabled) {
            $line .= $text_prefix . join($text_separator, @{$tmap}[@bytes]) . $text_suffix;
        }

        $line .= $record_separator;
        print {$output_handle} $line;
    }
}

sub dump_byte_field {
    my $bmap;
    my $buffer;
    my $byte_prefix;
    my $byte_separator;
    my $byte_suffix;
    my @bytes;
    my $bytes_read;
    my $chunk;
    my $first_chunk;
    my $input_handle;
    my $input_maxbuf;
    my $input_read;
    my $need;
    my $output_handle;
    my $record_length;
    my $record_separator;
    my $remaining;
    my $to_read;
    my $total_read;

    #
    # Fast path when only the BYTE field is enabled. When $DUMP_record_length
    # is 0, chunks are streamed directly without buffering the entire input.
    #

    ($input_handle, $output_handle) = @_;

    $bmap = $byte_map;
    $byte_prefix = $BYTE_indent . $BYTE_prefix;
    $byte_separator = $BYTE_separator;
    $byte_suffix = $BYTE_suffix;
    $input_maxbuf = $DUMP_input_maxbuf;
    $input_read = $DUMP_input_read;
    $record_length = $DUMP_record_length;
    $record_separator = $DUMP_record_separator;
    $remaining = $input_read;

    if ($record_length > 0) {
        while (1) {
            if ($input_read > 0) {
                last if $remaining <= 0;
                $to_read = ($remaining < $record_length) ? $remaining : $record_length;
            } else {
                $to_read = $record_length;
            }

            $buffer = "";
            $total_read = 0;
            while ($total_read < $to_read) {
                $need = $to_read - $total_read;
                $bytes_read = read($input_handle, $chunk, $need);
                if (!defined($bytes_read)) {
                    user_error("problem reading input:", $!);
                }
                last if $bytes_read == 0;
                $buffer .= $chunk;
                $total_read += $bytes_read;
            }

            last if $total_read == 0;
            $remaining -= $total_read if $input_read > 0;

            @bytes = unpack("C*", $buffer);
            print {$output_handle} $byte_prefix . join($byte_separator, @{$bmap}[@bytes]) . $byte_suffix . $record_separator;
        }
    } else {
        $first_chunk = 1;
        while (1) {
            if ($input_read > 0) {
                last if $remaining <= 0;
                $to_read = ($remaining < $input_maxbuf) ? $remaining : $input_maxbuf;
            } else {
                $to_read = $input_maxbuf;
            }

            $bytes_read = read($input_handle, $chunk, $to_read);
            if (!defined($bytes_read)) {
                user_error("problem reading input:", $!);
            }
            last if $bytes_read == 0;
            $remaining -= $bytes_read if $input_read > 0;

            @bytes = unpack("C*", $chunk);
            if ($first_chunk) {
                print {$output_handle} $byte_prefix;
                $first_chunk = 0;
            } else {
                print {$output_handle} $byte_separator;
            }
            print {$output_handle} join($byte_separator, @{$bmap}[@bytes]);
        }

        if (!$first_chunk) {
            print {$output_handle} $byte_suffix . $record_separator;
        }
    }
}

sub dump_stream {
    my $buffer;
    my $bytes_read;
    my $input_handle;
    my $output_handle;
    my $remaining;
    my $to_read;

    #
    # Positions the input stream at $DUMP_input_start (using seek() when
    # possible, falling back to chunked reads for pipes and other non-seekable
    # streams) and dispatches to the appropriate dump routine.
    #

    ($input_handle, $output_handle) = @_;

    if ($DUMP_input_start > 0) {
        if (!seek($input_handle, $DUMP_input_start, 0)) {
            $remaining = $DUMP_input_start;
            while ($remaining > 0) {
                $to_read = ($remaining < $DUMP_input_maxbuf) ? $remaining : $DUMP_input_maxbuf;
                $bytes_read = read($input_handle, $buffer, $to_read);
                if (!defined($bytes_read)) {
                    user_error("problem skipping input:", $!);
                }
                last if $bytes_read == 0;
                $remaining -= $bytes_read;
            }
        }
    }

    if ($DUMP_field_flags == $BYTE_field_flag) {
        dump_byte_field($input_handle, $output_handle);
    } elsif ($DUMP_field_flags == $TEXT_field_flag) {
        dump_text_field($input_handle, $output_handle);
    } elsif ($DUMP_record_length == 0) {
        dump_all_single_record($input_handle, $output_handle);
    } else {
        dump_all($input_handle, $output_handle);
    }
}

sub dump_text_field {
    my $buffer;
    my @bytes;
    my $bytes_read;
    my $chunk;
    my $first_chunk;
    my $input_handle;
    my $input_maxbuf;
    my $input_read;
    my $need;
    my $output_handle;
    my $record_length;
    my $record_separator;
    my $remaining;
    my $text_prefix;
    my $text_separator;
    my $text_suffix;
    my $tmap;
    my $to_read;
    my $total_read;

    #
    # Fast path when only the TEXT field is enabled. Mirrors dump_byte_field()
    # and streams chunks directly when $DUMP_record_length is 0.
    #

    ($input_handle, $output_handle) = @_;

    $input_maxbuf = $DUMP_input_maxbuf;
    $input_read = $DUMP_input_read;
    $record_length = $DUMP_record_length;
    $record_separator = $DUMP_record_separator;
    $remaining = $input_read;
    $text_prefix = $TEXT_indent . $TEXT_prefix;
    $text_separator = $TEXT_separator;
    $text_suffix = $TEXT_suffix;
    $tmap = $text_map;

    if ($record_length > 0) {
        while (1) {
            if ($input_read > 0) {
                last if $remaining <= 0;
                $to_read = ($remaining < $record_length) ? $remaining : $record_length;
            } else {
                $to_read = $record_length;
            }

            $buffer = "";
            $total_read = 0;
            while ($total_read < $to_read) {
                $need = $to_read - $total_read;
                $bytes_read = read($input_handle, $chunk, $need);
                if (!defined($bytes_read)) {
                    user_error("problem reading input:", $!);
                }
                last if $bytes_read == 0;
                $buffer .= $chunk;
                $total_read += $bytes_read;
            }

            last if $total_read == 0;
            $remaining -= $total_read if $input_read > 0;

            @bytes = unpack("C*", $buffer);
            print {$output_handle} $text_prefix . join($text_separator, @{$tmap}[@bytes]) . $text_suffix . $record_separator;
        }
    } else {
        $first_chunk = 1;
        while (1) {
            if ($input_read > 0) {
                last if $remaining <= 0;
                $to_read = ($remaining < $input_maxbuf) ? $remaining : $input_maxbuf;
            } else {
                $to_read = $input_maxbuf;
            }

            $bytes_read = read($input_handle, $chunk, $to_read);
            if (!defined($bytes_read)) {
                user_error("problem reading input:", $!);
            }
            last if $bytes_read == 0;
            $remaining -= $bytes_read if $input_read > 0;

            @bytes = unpack("C*", $chunk);
            if ($first_chunk) {
                print {$output_handle} $text_prefix;
                $first_chunk = 0;
            } else {
                print {$output_handle} $text_separator;
            }
            print {$output_handle} join($text_separator, @{$tmap}[@bytes]);
        }

        if (!$first_chunk) {
            print {$output_handle} $text_suffix . $record_separator;
        }
    }
}

sub help {
    my $line;

    #
    # Prints the embedded documentation stored in the __DATA__ section.
    #

    while ($line = <DATA>) {
        print STDOUT $line;
    }
}

sub initialize {
    #
    # Five-stage initialization pipeline. Each stage depends on values finalized
    # by the earlier stages, so the call order is fixed.
    #

    initialize1_fields();
    initialize2_field_widths();
    initialize3_layout();
    initialize4_maps();
    initialize5_attributes();
}

sub initialize1_fields {
    my $format_char;
    my $width;

    #
    # Stage 1: Validates cross-option constraints and resolves the ADDR, TEXT,
    # and BYTE field formats, widths, and mapping table names.
    #

    if ($DUMP_record_length_limit > 0 && $DUMP_record_length > $DUMP_record_length_limit) {
        user_error("record length", delimit($DUMP_record_length), "exceeds the limit of", delimit($DUMP_record_length_limit));
    }

    if ($BYTE_output eq "EMPTY" && $TEXT_output eq "EMPTY") {
        user_error("byte and text fields can't both be empty");
    }

    $DUMP_field_flags = 0;
    $DUMP_field_flags |= $ADDR_field_flag if $ADDR_output ne "EMPTY";
    $DUMP_field_flags |= $BYTE_field_flag if $BYTE_output ne "EMPTY";
    $DUMP_field_flags |= $TEXT_field_flag if $TEXT_output ne "EMPTY";

    #
    # ADDR field settings.
    #

    if ($ADDR_output eq "HEX-LOWER") {
        $ADDR_radix = 16;
        $ADDR_format_width_limit = 16;
        $format_char = "x";
    } elsif ($ADDR_output eq "HEX-UPPER") {
        $ADDR_radix = 16;
        $ADDR_format_width_limit = 16;
        $format_char = "X";
    } elsif ($ADDR_output eq "OCTAL") {
        $ADDR_radix = 8;
        $ADDR_format_width_limit = 22;
        $format_char = "o";
    } elsif ($ADDR_output eq "DECIMAL") {
        $ADDR_radix = 10;
        $ADDR_format_width_limit = 20;
        $format_char = "d";
    } elsif ($ADDR_output eq "EMPTY") {
        $ADDR_radix = 0;
        $ADDR_format_width_limit = 0;
        $format_char = "";
    } else {
        internal_error("ADDR_output", delimit($ADDR_output), "has not been implemented");
    }

    if ($ADDR_output ne "EMPTY") {
        if ($ADDR_format_width eq "") {
            $ADDR_format_width = $ADDR_format_width_default;
        }
        $width = int($ADDR_format_width);
        if ($ADDR_format_width_limit > 0 && $width > $ADDR_format_width_limit) {
            user_error("address width", delimit($ADDR_format_width), "exceeds the limit of", delimit($ADDR_format_width_limit));
        }
        $ADDR_digits = $width;
        $ADDR_format = "%" . $ADDR_format_width . $format_char;
        $ADDR_padding = (index($ADDR_format_width, "0") == 0) ? "0" : " ";
    } else {
        $ADDR_format_width = "0";
        $ADDR_digits = 0;
        $ADDR_format = "";
        $ADDR_padding = " ";
    }

    #
    # TEXT field settings.
    #

    if ($TEXT_output eq "ASCII") {
        $TEXT_chars_per_octet = 1;
        $TEXT_map = "ASCII_TEXT_MAP";
        $TEXT_unexpanded_string = $DUMP_unexpanded_char;
    } elsif ($TEXT_output eq "UNICODE") {
        $TEXT_chars_per_octet = 1;
        $TEXT_map = "UNICODE_TEXT_MAP";
        $TEXT_unexpanded_string = $DUMP_unexpanded_char;
    } elsif ($TEXT_output eq "CARET") {
        $TEXT_chars_per_octet = 2;
        $TEXT_map = "CARET_TEXT_MAP";
        $TEXT_unexpanded_string = $DUMP_unexpanded_char x 2;
    } elsif ($TEXT_output eq "CARET_ESCAPE") {
        $TEXT_chars_per_octet = 2;
        $TEXT_map = "CARET_ESCAPE_TEXT_MAP";
        $TEXT_unexpanded_string = $DUMP_unexpanded_char x 2;
    } elsif ($TEXT_output eq "EMPTY") {
        $TEXT_chars_per_octet = 0;
        $TEXT_map = "";
        $TEXT_unexpanded_string = "";
        $BYTE_field_separator = "";
        $DUMP_layout = $DUMP_layout_default;
    } else {
        internal_error("TEXT_output", delimit($TEXT_output), "has not been implemented");
    }

    #
    # BYTE field settings.
    #

    if ($BYTE_output eq "BINARY") {
        $BYTE_digits_per_octet = 8;
        $BYTE_map = "BINARY_BYTE_MAP";
    } elsif ($BYTE_output eq "OCTAL") {
        $BYTE_digits_per_octet = 3;
        $BYTE_map = "OCTAL_BYTE_MAP";
    } elsif ($BYTE_output eq "DECIMAL") {
        $BYTE_digits_per_octet = 3;
        $BYTE_map = "DECIMAL_BYTE_MAP";
    } elsif ($BYTE_output eq "HEX-LOWER") {
        $BYTE_digits_per_octet = 2;
        $BYTE_map = "HEX_LOWER_BYTE_MAP";
    } elsif ($BYTE_output eq "HEX-UPPER") {
        $BYTE_digits_per_octet = 2;
        $BYTE_map = "HEX_UPPER_BYTE_MAP";
    } elsif ($BYTE_output eq "EMPTY") {
        $BYTE_digits_per_octet = 0;
        $BYTE_map = "";
        $DUMP_layout = $DUMP_layout_default;
    } else {
        internal_error("BYTE_output", delimit($BYTE_output), "has not been implemented");
    }
}

sub initialize2_field_widths {
    #
    # Stage 2: Computes character lengths (accounting for multibyte encodings)
    # for all field prefixes, suffixes, and separators, and determines whether
    # short final records need BYTE field padding.
    #

    $ADDR_field_separator_size = char_length($ADDR_field_separator);
    $ADDR_prefix_size = char_length($ADDR_prefix);
    $ADDR_suffix_size = char_length($ADDR_suffix);

    $BYTE_prefix_size = char_length($BYTE_prefix);
    $BYTE_separator_size = char_length($BYTE_separator);
    $BYTE_suffix_size = char_length($BYTE_suffix);

    $TEXT_prefix_size = char_length($TEXT_prefix);
    $TEXT_separator_size = char_length($TEXT_separator);
    $TEXT_suffix_size = char_length($TEXT_suffix);

    if ($DUMP_record_length > 0) {
        if ($BYTE_output eq "EMPTY" || $TEXT_output eq "EMPTY" || $DUMP_layout eq "NARROW") {
            $BYTE_field_width = 0;
        } else {
            $BYTE_field_width = $DUMP_record_length * ($BYTE_digits_per_octet + $BYTE_separator_size) - $BYTE_separator_size;
        }
    } else {
        $BYTE_field_width = 0;
    }
}

sub initialize3_layout {
    my $padding;

    #
    # Stage 3: For NARROW layout, places the TEXT field on its own line below
    # the BYTE field and stretches/indents prefixes and separators so every
    # text representation aligns directly beneath its corresponding byte.
    #

    if ($DUMP_layout eq "NARROW") {
        $BYTE_field_separator = "\n";

        $padding = $BYTE_prefix_size - $TEXT_prefix_size;
        if ($padding > 0) {
            $TEXT_indent = $TEXT_indent . (" " x $padding);
        } elsif ($padding < 0) {
            $BYTE_indent = $BYTE_indent . (" " x (-$padding));
        }

        $padding = $BYTE_digits_per_octet - $TEXT_chars_per_octet + $BYTE_separator_size - $TEXT_separator_size;
        if ($padding > 0) {
            $TEXT_separator = $TEXT_separator . (" " x $padding);
            $TEXT_separator_size = char_length($TEXT_separator);
        } elsif ($padding < 0) {
            $BYTE_separator = $BYTE_separator . (" " x (-$padding));
            $BYTE_separator_size = char_length($BYTE_separator);
        }

        $padding = $BYTE_digits_per_octet - $TEXT_chars_per_octet;
        if ($padding > 0) {
            $TEXT_prefix = $TEXT_prefix . (" " x $padding);
            $TEXT_prefix_size = char_length($TEXT_prefix);
        } elsif ($padding < 0) {
            internal_error("chars per octet exceeds digits per octet");
        }

        if ($ADDR_output ne "EMPTY") {
            $padding = $ADDR_prefix_size + $ADDR_digits + $ADDR_suffix_size + $ADDR_field_separator_size;
            if ($padding > 0) {
                $TEXT_indent = $TEXT_indent . (" " x $padding);
            }
        }
    } elsif ($DUMP_layout ne "WIDE") {
        internal_error("layout", delimit($DUMP_layout), "has not been implemented");
    }
}

sub initialize4_maps {
    my $code;
    my $encoded;
    my $index;
    my $prefix;
    my $source_map;

    #
    # Stage 4: Builds the 256-entry $byte_map and expands the selected
    # $text_map template by encoding each "\uXXXX" code point into the user's
    # locale (falling back to $TEXT_unexpanded_string on encoding failure).
    #

    if ($BYTE_output eq "BINARY") {
        $byte_map = [ map { sprintf("%08b", $_) } (0 .. 255) ];
    } elsif ($BYTE_output eq "OCTAL") {
        $byte_map = [ map { sprintf("%03o", $_) } (0 .. 255) ];
    } elsif ($BYTE_output eq "DECIMAL") {
        $byte_map = [ map { sprintf("%3d", $_) } (0 .. 255) ];
    } elsif ($BYTE_output eq "HEX-LOWER") {
        $byte_map = [ map { sprintf("%02x", $_) } (0 .. 255) ];
    } elsif ($BYTE_output eq "HEX-UPPER") {
        $byte_map = [ map { sprintf("%02X", $_) } (0 .. 255) ];
    } elsif ($BYTE_output eq "EMPTY") {
        $byte_map = undef;
    } else {
        internal_error("BYTE_output", delimit($BYTE_output), "has not been implemented");
    }

    if ($TEXT_output ne "EMPTY") {
        $source_map = $TEXT_MAPS{$TEXT_map};
        if (!defined($source_map)) {
            internal_error("TEXT_map", delimit($TEXT_map), "not found");
        }
        $text_map = [ @{$source_map} ];

        for ($index = 0; $index < 256; $index++) {
            if (matched($text_map->[$index], '^(.*)(\\\\u([0123456789abcdefABCDEF]{4}))$')) {
                $prefix = $cached_groups[1];
                $code = hex($cached_groups[3]);
                eval {
                    $encoded = encode($user_encoding, chr($code), FB_CROAK | LEAVE_SRC);
                };
                if ($@) {
                    $text_map->[$index] = $TEXT_unexpanded_string;
                } else {
                    $text_map->[$index] = $prefix . $encoded;
                }
            }
        }
    } else {
        $text_map = undef;
    }
}

sub initialize5_attributes {
    my $attribute;
    my $escape;
    my $index;
    my $reset;
    my $table;

    #
    # Stage 5: Wraps entries in $byte_map and $text_map with any ANSI
    # background and foreground escape sequences assigned by color options.
    # Baking the escapes into the lookup tables keeps the dump loops free of
    # per-byte color checks.
    #

    $reset = $ANSI_ESCAPE{"RESET.attributes"};

    if (defined($byte_map)) {
        $table = $ATTRIBUTE_TABLES{"BYTE_BACKGROUND"};
        if (defined($table)) {
            for ($index = 0; $index < 256; $index++) {
                $attribute = $table->[$index];
                if (defined($attribute)) {
                    $escape = $ANSI_ESCAPE{"BACKGROUND." . $attribute};
                    if (defined($escape) && $escape ne "") {
                        $byte_map->[$index] = $escape . $byte_map->[$index] . $reset;
                    }
                }
            }
        }

        $table = $ATTRIBUTE_TABLES{"BYTE_FOREGROUND"};
        if (defined($table)) {
            for ($index = 0; $index < 256; $index++) {
                $attribute = $table->[$index];
                if (defined($attribute)) {
                    $escape = $ANSI_ESCAPE{"FOREGROUND." . $attribute};
                    if (defined($escape) && $escape ne "") {
                        $byte_map->[$index] = $escape . $byte_map->[$index] . $reset;
                    }
                }
            }
        }
    }

    if (defined($text_map)) {
        $table = $ATTRIBUTE_TABLES{"TEXT_BACKGROUND"};
        if (defined($table)) {
            for ($index = 0; $index < 256; $index++) {
                $attribute = $table->[$index];
                if (defined($attribute)) {
                    $escape = $ANSI_ESCAPE{"BACKGROUND." . $attribute};
                    if (defined($escape) && $escape ne "") {
                        $text_map->[$index] = $escape . $text_map->[$index] . $reset;
                    }
                }
            }
        }

        $table = $ATTRIBUTE_TABLES{"TEXT_FOREGROUND"};
        if (defined($table)) {
            for ($index = 0; $index < 256; $index++) {
                $attribute = $table->[$index];
                if (defined($attribute)) {
                    $escape = $ANSI_ESCAPE{"FOREGROUND." . $attribute};
                    if (defined($escape) && $escape ne "") {
                        $text_map->[$index] = $escape . $text_map->[$index] . $reset;
                    }
                }
            }
        }
    }
}

sub options {
    my $arg;
    my @args;
    my $color;
    my $index;
    my $key;
    my $optarg;
    my $optname;
    my $selector;
    my $style;
    my $value;

    #
    # Processes command line options in order, stopping at "-", "--", or the
    # first non-option argument. Records the count in $arguments_consumed so
    # main can pass the remaining arguments to arguments().
    #

    @args = @_;
    $arguments_consumed = 0;

    for ($index = 0; $index < scalar(@args); $index++) {
        $arg = $args[$index];

        if ($arg eq "-") {
            last;
        } elsif ($arg eq "--") {
            $arguments_consumed++;
            last;
        } elsif (index($arg, "-") != 0) {
            last;
        }

        $arguments_consumed++;

        if (matched($arg, '^(--[a-zA-Z0-9-]+)=(.*)$')) {
            $optname = $cached_groups[1];
            $optarg = $cached_groups[2];
        } else {
            $optname = $arg;
            $optarg = undef;
        }

        if ($optname eq "--addr") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*([a-zA-Z]+)[ \t]*([:][ \t]*(0?[1-9][0-9]*)[ \t]*)?$')) {
                $style = $cached_groups[1];
                if ($style eq "decimal") {
                    $ADDR_output = "DECIMAL";
                    $ADDR_format_width = "";
                } elsif ($style eq "hex") {
                    $ADDR_output = "HEX-LOWER";
                    $ADDR_format_width = "";
                } elsif ($style eq "HEX") {
                    $ADDR_output = "HEX-UPPER";
                    $ADDR_format_width = "";
                } elsif ($style eq "octal") {
                    $ADDR_output = "OCTAL";
                    $ADDR_format_width = "";
                } elsif ($style eq "xxd") {
                    $ADDR_output = "HEX-LOWER";
                    $ADDR_format_width = $ADDR_format_width_default_xxd;
                } elsif ($style eq "empty") {
                    if (defined($cached_groups[3])) {
                        user_error("width not allowed with", delimit($optarg), "in option", delimit($optname));
                    }
                    $ADDR_output = "EMPTY";
                    $ADDR_format_width = "";
                } else {
                    user_error("invalid address style", delimit($style), "in option", delimit($optname));
                }
                if ($ADDR_output ne "EMPTY" && defined($cached_groups[3])) {
                    $ADDR_format_width = $cached_groups[3];
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--addr-prefix") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $ADDR_prefix = $optarg;
        } elsif ($optname eq "--addr-suffix") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $ADDR_suffix = $optarg;
        } elsif ($optname eq "--background" || $optname eq "--byte-background" || $optname eq "--text-background") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \t]*([:][ \t]*(.*))?$')) {
                $color = lc($cached_groups[1]);
                $selector = defined($cached_groups[4]) ? $cached_groups[4] : "0x(00-FF)";
                if (!exists($ANSI_ESCAPE{"BACKGROUND." . $color})) {
                    user_error("invalid background color", delimit($color), "in option", delimit($optname));
                }
                if ($optname eq "--background" || $optname eq "--byte-background") {
                    byte_selector($color, $selector, get_attribute_table("BYTE_BACKGROUND"));
                }
                if ($optname eq "--background" || $optname eq "--text-background") {
                    byte_selector($color, $selector, get_attribute_table("TEXT_BACKGROUND"));
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--byte") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*([a-zA-Z]+)[ \t]*([:][ \t]*([0-9]+)[ \t]*)?$')) {
                $style = $cached_groups[1];
                if ($style eq "binary") {
                    $BYTE_output = "BINARY";
                } elsif ($style eq "decimal") {
                    $BYTE_output = "DECIMAL";
                } elsif ($style eq "hex" || $style eq "xxd") {
                    $BYTE_output = "HEX-LOWER";
                } elsif ($style eq "HEX") {
                    $BYTE_output = "HEX-UPPER";
                } elsif ($style eq "octal") {
                    $BYTE_output = "OCTAL";
                } elsif ($style eq "empty") {
                    $BYTE_output = "EMPTY";
                } else {
                    user_error("invalid byte style", delimit($style), "in option", delimit($optname));
                }
                if (defined($cached_groups[3])) {
                    $DUMP_record_length = int($cached_groups[3]);
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--byte-prefix") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $BYTE_prefix = $optarg;
        } elsif ($optname eq "--byte-separator") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $BYTE_separator = $optarg;
        } elsif ($optname eq "--byte-suffix") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $BYTE_suffix = $optarg;
        } elsif ($optname eq "--copyright") {
            print STDOUT $PROGRAM_COPYRIGHT . "\n";
            exit(0);
        } elsif ($optname eq "--debug") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            for $key (split(/[ \t,]+/, lc($optarg))) {
                next if $key eq "";
                if ($key eq "background") {
                    $DEBUG_background = 1;
                } elsif ($key eq "bytemap") {
                    $DEBUG_bytemap = 1;
                } elsif ($key eq "foreground") {
                    $DEBUG_foreground = 1;
                } elsif ($key eq "settings") {
                    $DEBUG_settings = 1;
                } elsif ($key eq "textmap") {
                    $DEBUG_textmap = 1;
                } else {
                    user_error("invalid debug key", delimit($key), "in option", delimit($optname));
                }
            }
        } elsif ($optname eq "--foreground" || $optname eq "--byte-foreground" || $optname eq "--text-foreground") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*([a-zA-Z]+([-][a-zA-Z]+)*)[ \t]*([:][ \t]*(.*))?$')) {
                $color = lc($cached_groups[1]);
                $selector = defined($cached_groups[4]) ? $cached_groups[4] : "0x(00-FF)";
                if (!exists($ANSI_ESCAPE{"FOREGROUND." . $color})) {
                    user_error("invalid foreground color", delimit($color), "in option", delimit($optname));
                }
                if ($optname eq "--foreground" || $optname eq "--byte-foreground") {
                    byte_selector($color, $selector, get_attribute_table("BYTE_FOREGROUND"));
                }
                if ($optname eq "--foreground" || $optname eq "--text-foreground") {
                    byte_selector($color, $selector, get_attribute_table("TEXT_FOREGROUND"));
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--help" || $optname eq "-?") {
            help();
            exit(0);
        } elsif ($optname eq "--length") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            $value = parse_integer($optarg);
            if (!defined($value) || $value < 0) {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
            $DUMP_record_length = $value;
        } elsif ($optname eq "--length-limit") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            $value = parse_integer($optarg);
            if (!defined($value) || $value < 0) {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
            $DUMP_record_length_limit = $value;
        } elsif ($optname eq "--license") {
            print STDOUT $PROGRAM_LICENSE . "\n";
            exit(0);
        } elsif ($optname eq "--narrow") {
            $DUMP_layout = "NARROW";
        } elsif ($optname eq "--read") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            $value = parse_integer($optarg);
            if (!defined($value) || $value < 0) {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
            $DUMP_input_read = $value;
        } elsif ($optname eq "--spacing") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*(single|1|double|2|triple|3)[ \t]*$')) {
                $value = $cached_groups[1];
                if ($value eq "single" || $value eq "1") {
                    $DUMP_record_separator = "\n";
                } elsif ($value eq "double" || $value eq "2") {
                    $DUMP_record_separator = "\n\n";
                } elsif ($value eq "triple" || $value eq "3") {
                    $DUMP_record_separator = "\n\n\n";
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--start") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*([^: \t]+)[ \t]*([:][ \t]*([^: \t]+)[ \t]*)?$')) {
                $value = parse_integer($cached_groups[1]);
                if (!defined($value) || $value < 0) {
                    user_error("invalid start offset", delimit($cached_groups[1]), "in option", delimit($optname));
                }
                $DUMP_input_start = $value;
                if (defined($cached_groups[3])) {
                    $value = parse_integer($cached_groups[3]);
                    if (!defined($value) || $value < 0) {
                        user_error("invalid output start address", delimit($cached_groups[3]), "in option", delimit($optname));
                    }
                    $DUMP_output_start = $value;
                } else {
                    $DUMP_output_start = $DUMP_input_start;
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--text") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (matched($optarg, '^[ \t]*([a-zA-Z]+)[ \t]*([:][ \t]*([0-9]+)[ \t]*)?$')) {
                $style = $cached_groups[1];
                if ($style eq "ascii" || $style eq "xxd") {
                    $TEXT_output = "ASCII";
                } elsif ($style eq "unicode") {
                    $TEXT_output = "UNICODE";
                } elsif ($style eq "caret") {
                    $TEXT_output = "CARET";
                } elsif ($style eq "escape") {
                    $TEXT_output = "CARET_ESCAPE";
                } elsif ($style eq "empty") {
                    $TEXT_output = "EMPTY";
                } else {
                    user_error("invalid text style", delimit($style), "in option", delimit($optname));
                }
                if (defined($cached_groups[3])) {
                    $DUMP_record_length = int($cached_groups[3]);
                }
            } else {
                user_error("invalid argument", delimit($optarg), "for option", delimit($optname));
            }
        } elsif ($optname eq "--text-prefix") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $TEXT_prefix = $optarg;
        } elsif ($optname eq "--text-suffix") {
            if (!defined($optarg)) {
                user_error("option", delimit($optname), "requires an argument");
            }
            if (!is_user_printable($optarg)) {
                user_error("argument", delimit($optarg), "for option", delimit($optname), "contains unprintable characters");
            }
            $TEXT_suffix = $optarg;
        } elsif ($optname eq "--version") {
            print STDOUT $PROGRAM_VERSION . "\n";
            exit(0);
        } elsif ($optname eq "--wide") {
            $DUMP_layout = "WIDE";
        } else {
            user_error("invalid option", delimit($arg));
        }
    }
}

sub setup {
    my $codeset;

    #
    # Detects the user's locale character encoding and puts STDOUT in raw mode
    # so pre-encoded byte sequences in $text_map are written without extra
    # PerlIO translation.
    #

    setlocale(LC_ALL, "");
    $codeset = langinfo(CODESET);
    if (defined($codeset) && $codeset ne "") {
        $user_encoding = $codeset;
    } else {
        $user_encoding = "UTF-8";
    }

    binmode(STDOUT, ":raw");
}

###################################
#
# Helper Functions
#
###################################

sub char_length {
    my $decoded;
    my $string;

    #
    # Returns the character count (rather than byte count) of $string in the
    # user's locale encoding, falling back to byte length on decode errors.
    #

    ($string) = @_;

    eval {
        $decoded = decode($user_encoding, $string, FB_CROAK | LEAVE_SRC);
    };
    if ($@) {
        return length($string);
    }
    return length($decoded);
}

sub delimit {
    my $item;
    my @items;
    my $value;

    #
    # Wraps a scalar (or each element of an array reference) in double quotes
    # for consistent error and debug formatting.
    #

    ($value) = @_;

    if (ref($value) eq "ARRAY") {
        @items = ();
        for $item (@{$value}) {
            push(@items, delimit($item));
        }
        return join(" ", @items);
    }

    if (!defined($value)) {
        return "\"undef\"";
    }
    return "\"" . $value . "\"";
}

sub dump_attribute_table {
    my $col;
    my $name;
    my $prefix;
    my $row;
    my $table;
    my $value;

    #
    # Formats one of the 256-entry color attribute tables as a 16x16 grid on
    # STDERR for --debug=foreground and --debug=background.
    #

    ($name, $prefix) = @_;
    $table = $ATTRIBUTE_TABLES{$name};

    if (defined($table)) {
        printf STDERR "%s%s[%d]:\n", $prefix, $name, scalar(@{$table});
        for ($row = 0; $row < 16; $row++) {
            printf STDERR "%s   ", $prefix;
            for ($col = 0; $col < 16; $col++) {
                $value = $table->[16 * $row + $col];
                printf STDERR " %s", defined($value) ? $value : ".";
            }
            print STDERR "\n";
        }
        print STDERR "\n";
    }
}

sub error_handler {
    my $exit_code;
    my $message;
    my @messages;
    my $type;

    ($type, $exit_code, @messages) = @_;
    $message = join(" ", @messages);
    printf STDERR "%s: %s: %s\n", $PROGRAM_NAME, $type, $message;
    exit($exit_code);
}

sub get_attribute_table {
    my $name;

    #
    # Lazily allocates a 256-entry attribute table on first use so runs without
    # color options avoid unnecessary table setup.
    #

    ($name) = @_;
    if (!defined($ATTRIBUTE_TABLES{$name})) {
        $ATTRIBUTE_TABLES{$name} = [ (undef) x 256 ];
    }
    return $ATTRIBUTE_TABLES{$name};
}

sub internal_error {
    my @messages;

    @messages = @_;
    error_handler("InternalError", 2, @messages);
}

sub is_user_printable {
    my $decoded;
    my $string;

    #
    # Returns true if $string decodes cleanly in the user's locale and consists
    # entirely of printable characters (or is empty).
    #

    ($string) = @_;

    eval {
        $decoded = decode($user_encoding, $string, FB_CROAK | LEAVE_SRC);
    };
    if ($@) {
        return 0;
    }

    return ($decoded =~ /^\p{Print}*$/) ? 1 : 0;
}

sub matched {
    my $index;
    my $pattern;
    my $string;

    #
    # Matches $string against $pattern and caches the match groups in
    # @cached_groups (0-based, matching Bash's BASH_REMATCH and Java/Python
    # group(0..N)) using Perl's @- and @+ offset arrays.
    #

    ($string, $pattern) = @_;
    @cached_groups = ();

    if (defined($string) && $string =~ /$pattern/) {
        for ($index = 0; $index <= $#+; $index++) {
            if (defined($-[$index]) && defined($+[$index])) {
                push(@cached_groups, substr($string, $-[$index], $+[$index] - $-[$index]));
            } else {
                push(@cached_groups, undef);
            }
        }
        return 1;
    }
    return 0;
}

sub parse_integer {
    my $string;
    my $token;

    #
    # Parses a nonnegative C-style integer literal (hex 0x..., octal 0..., or
    # decimal) and returns undef if $string is not a valid integer.
    #

    ($string) = @_;

    if (matched($string, '^[ \t]*(0[xX][0-9a-fA-F]+|0[0-7]*|[1-9][0-9]*)[ \t]*$')) {
        $token = $cached_groups[1];
        if (lc(substr($token, 0, 2)) eq "0x") {
            return hex($token);
        } elsif (substr($token, 0, 1) eq "0") {
            return oct($token);
        } else {
            return int($token);
        }
    }
    return undef;
}

sub user_error {
    my @messages;

    @messages = @_;
    error_handler("Error", 1, @messages);
}

###################################
#
# Main Entry Point
#
###################################

setup();
options(@ARGV);
initialize();
debug();
arguments(@ARGV[$arguments_consumed .. $#ARGV]);

__DATA__
 SYNOPSIS
 ========

 bytedump-perl [OPTIONS] [FILE|-]

 DESCRIPTION
 ===========

 A program that generates a dump of the bytes in FILE, which must be a readable file
 that's not a directory. Standard input is read if the argument is missing or equal
 to '-'.

 This is a Perl implementation of the program that, unlike the original bash version,
 doesn't rely on xxd (or any other external program) to generate the dump. Occasional
 references to xxd in what follows are restricted to the style of the dumps that xxd
 can produce.

 OPTIONS
 =======

 Options are processed in the order they appear on the command line and options that
 are processed later take precedence. Option processing continues until there are no
 more arguments that start with a '-' character. The option '--', which is otherwise
 ignored, can be used to mark the end of the options. The argument '-', which always
 stands for standard input, also ends option processing.

 The documented options are:

     --addr=<style>
     --addr=<style>:<width>
         The <style> controls how addresses are displayed. It must be one of the
         case-dependent strings in the list:

             decimal - addresses are displayed in decimal (width=6)
                 hex - addresses are displayed in lowercase hex (width=6)
                 HEX - addresses are displayed in uppercase hex (width=6)
               octal - addresses are displayed in octal (width=6)
                 xxd - addresses are displayed in lowercase hex (width=08)

               empty - address fields are all empty

         The <width> that can be set using this option is the minimum <width> of
         the field, in digits, that's allocated for addresses. Each one is right
         justified in that field and padded on the left with spaces, or zeros, to
         fill the field. Zeros are only used for padding when the first digit of
         the <width> is 0, as it is in the xxd <style>.

         The default <style> is hex and the default <width>, for each <style>, is
         shown in the list.

     --addr-prefix=<string>
         Prepend <string> to the address in every record that's included in the
         dump. All characters in <string> must be printable or the <string> can
         be empty. The default prefix is the empty string.

     --addr-suffix=<string>
         Append <string> to the address in every record that's included in the
         dump. All characters in <string> must be printable or the <string> can
         be empty. The default suffix is a single colon (i.e., ":").

     --background=<color>
     --background=<color>:<selector>
         Sets the background <color> that's used when any of the bytes selected by
         <selector> are displayed in the dump's byte or text fields.

         The background <color> should be one of the names in the table

             red            alt-red            bright-red
             green          alt-green          bright-green
             blue           alt-blue           bright-blue
             cyan           alt-cyan           bright-cyan
             magenta        alt-magenta        bright-magenta
             yellow         alt-yellow         bright-yellow
             black          alt-black          bright-black
             white          alt-white          bright-white

         or the word

             reset

         which cancels any background color already assigned to the selected bytes.
         The relative brightness of a <color> tends to increase as you move to the
         right in the table.

         The <selector> is documented below in the SELECTORS section. If <selector>
         and the colon are omitted, <color> is applied to all bytes.

     --byte=<style>
     --byte=<style>:<length>
         The <style> controls how each byte is displayed and it must be one of the
         case-dependent strings in the list:

              binary - bytes are displayed in binary (base 2)
             decimal - bytes are displayed in decimal (base 10)
                 hex - bytes are displayed in lowercase hex (base 16)
                 HEX - bytes are displayed in uppercase hex (base 16)
               octal - bytes are displayed in octal (base 8)
                 xxd - bytes are displayed in lowercase hex (base 16)

               empty - byte fields are all empty. The byte and text fields can't
                       both be empty.

         The optional <length> must be a nonnegative integer that's used to set the
         maximum length of each record in the dump. See the --length option for more
         details.

     --byte-background=<color>
     --byte-background=<color>:<selector>
         Sets the background <color> that's used when any of the bytes selected by
         <selector> are displayed in the dump's byte field.

         The available <color> choices are listed under the --background option's
         description. The <selector> is documented below in the SELECTORS section.
         If <selector> and the colon are omitted, <color> is applied to all bytes.

     --byte-foreground=<color>
     --byte-foreground=<color>:<selector>
         Sets the foreground <color> that's used when any of the bytes selected by
         <selector> are displayed in the dump's byte field.

         The available <color> choices are listed under the --foreground option's
         description. The <selector> is documented below in the SELECTORS section.
         If <selector> and the colon are omitted, <color> is applied to all bytes.

     --byte-prefix=<string>
         Prepend <string> to the byte field in every record that's included in the
         dump. All characters in <string> must be printable or the <string> can be
         empty. The default prefix is the empty string.

     --byte-separator=<string>
         Use <string> to separate individual bytes in every record that's included
         in the dump. All characters in <string> must be printable or the <string>
         can be empty. The default separator is a single space (i.e., " ").

     --byte-suffix=<string>
         Append <string> to the byte field in every record that's included in the
         dump. All characters in <string> must be printable or the <string> can be
         empty. The default suffix is the empty string.

     --copyright
         Print copyright information on standard output and then exit.

     --foreground=<color>
     --foreground=<color>:<selector>
         Sets the foreground <color> that's used when any of the bytes selected by
         <selector> are displayed in the dump's byte or text fields.

         The foreground <color> should be one of the names in the table

             red            alt-red            bright-red
             green          alt-green          bright-green
             blue           alt-blue           bright-blue
             cyan           alt-cyan           bright-cyan
             magenta        alt-magenta        bright-magenta
             yellow         alt-yellow         bright-yellow
             black          alt-black          bright-black
             white          alt-white          bright-white

             blink-red      blink-alt-red      blink-bright-red
             blink-green    blink-alt-green    blink-bright-green
             blink-blue     blink-alt-blue     blink-bright-blue
             blink-cyan     blink-alt-cyan     blink-bright-cyan
             blink-magenta  blink-alt-magenta  blink-bright-magenta
             blink-yellow   blink-alt-yellow   blink-bright-yellow
             blink-black    blink-alt-black    blink-bright-black
             blink-white    blink-alt-white    blink-bright-white

         or the word

             reset

         which cancels any foreground color already assigned to the selected bytes.
         The relative brightness of a <color> tends to increase as you move to the
         right in the table. Foreground colors that start with the "blink-" prefix
         cause all characters displayed in that <color> to blink.

         The <selector> is documented below in the SELECTORS section. If <selector>
         and the colon are omitted, <color> is applied to all bytes.

      -?
     --help
         Print the internal documentation about the program on standard output and
         then exit.

     --length=<length>
         A <length> that's a positive integer is the maximum number of bytes, read
         from the input file, that can be displayed in a single record. Each record
         in a dump, except perhaps the last one, represents exactly <length> input
         file bytes. Each record's byte and text field components are two different
         ways that the dump can use to display those <length> input file bytes. As
         a convenience the --byte and --text options can also set the <length>.

         The default <length> is 16 bytes. If <length> is 0, the entire input file
         is displayed in a single record.

     --license
         Print licensing information on standard output and then exit.

     --narrow
         Each record in the dump starts on a new line, but in this layout style
         only the address and byte fields are printed next to each other on that
         line. The text field prints on the next line, but everything is carefully
         adjusted so each character ends up directly below its corresponding byte.
         The vertical alignment constraints mean that strings set using unrelated
         options (e.g., --byte-separator) may occasionally have to be padded with
         spaces.

         This option is ignored and the default layout style, which is described
         in the --wide option, is used whenever the byte field or the text field
         is empty.

     --read=<count>
         Stop the dump after reading <count> bytes from the input file. <count>
         must be a nonnegative integer and when it's 0 the entire input file is
         read. The default <count> is 0.

     --spacing=<separation>
         The number of newlines used to separate individual records in the dump is
         specified by <separation>, which must be one of the values in the list:

             single - use one newline separate records
                  1 - synonym for single

             double - use two newlines to separate records
                  2 - synonym for double

             triple - use three newlines to separate records
                  3 - synonym for triple

         The default <separation> is single (or 1).

         See the description of the --length option if you want to dump the entire
         input file as a single record. This option only covers the spacing between
         individual records in the dump.

     --start=<address>
     --start=<address>:<output-address>
         Start the dump with the byte at <address> in the input file and use it,
         or the optional <output-address>, as the address that's attached to the
         first record in the output dump. The <address> and <output-address> must
         be nonnegative integers. The default <address> is 0.

     --text=<style>
     --text=<style>:<length>
         The <style> selects the character strings that are used to represent each
         byte in the dump's text field. It must be one of the names in the list:

               ascii - one character strings that only identify bytes that are
                       printable ASCII characters. All other bytes, even the ones
                       that are classified as printable Unicode code points, are
                       represented by a period (i.e., ".").

             unicode - one character strings that identify all bytes that represent
                       printable Unicode code points using the character assigned to
                       to that code point. The rest of the bytes are all represented
                       using a period (i.e., ".").

                       Any byte representing a character that perl determines can't
                       be displayed in the user's locale is replaced by one question
                       mark (i.e., "?").

               caret - two character strings that use a custom extension of caret
                       notation to uniquely represent every byte. Bytes that are
                       printable Unicode code points are represented by character
                       strings that start with a space and end with the printable
                       Unicode character assigned to that byte.

                       The rest of the bytes are assigned to Unicode code points
                       that aren't printable characters. The two character strings
                       used to represent them all start with a caret (i.e., "^")
                       and end with a unique printable character that's selected
                       using the formula

                           (byte + 0x40) % 0x80

                       when the unprintable byte is ASCII (i.e., byte < 0x80) and

                           (byte + 0x40) % 0x80 + 0x80

                       when it's not ASCII (i.e., byte >= 0x80). The extension of
                       caret notation beyond ASCII was done to make sure each byte
                       in an input file could be identified from the two character
                       strings displayed in the text field. It's not a necessary
                       constraint, because the byte field is always available, but
                       it seems like reasonable goal.

                       Any byte representing a character that perl determines can't
                       be displayed in the user's locale is replaced by two question
                       marks (i.e., "??").

              escape - two character strings that use C-style escapes to represent
                       unprintable bytes with numeric values that are the same as
                       two character C-style backslash escape sequences. All other
                       bytes are represented by two character strings described in
                       the caret <style> section.

                       Any byte representing a character that perl determines can't
                       be displayed in the user's locale is replaced by two question
                       marks (i.e., "??").

                 xxd - duplicates the text field display style that the xxd command
                       produces. It's just a synonym for ascii and is only included
                       for consistency with the --addr and --byte options.

               empty - text fields are all empty. The text and byte fields can't
                       both be empty.

         The default <style> is ascii.

         The optional <length> must be a nonnegative integer that's used to set the
         maximum length of each record in the dump. See the --length option for more
         details.

     --text-background=<color>
     --text-background=<color>:<selector>
         Sets the background <color> that's used when any of the bytes selected by
         <selector> are displayed in the dump's text field.

         The available <color> choices are listed under the --background option's
         description. The <selector> is documented below in the SELECTORS section.
         If <selector> and the colon are omitted, <color> is applied to all bytes.

     --text-foreground=<color>
     --text-foreground=<color>:<selector>
         Sets the foreground <color> that's used when any of the bytes selected by
         <selector> are displayed in the dump's text field.

         The available <color> choices are listed under the --foreground option's
         description. The <selector> is documented below in the SELECTORS section.
         If <selector> and the colon are omitted, <color> is applied to all bytes.

     --text-prefix=<string>
         Prepend <string> to the text field in every record that's included in the
         dump. All characters in <string> must be printable or the <string> can be
         empty. The default prefix is the empty string.

     --text-suffix=<string>
         Append <string> to the text field in every record that's included in the
         dump. All characters in <string> must be printable or the <string> can be
         empty. The default suffix is the empty string.

     --version
         Print version information on standard output and then exit.

     --wide
         Each record in a dump always starts on a new line and in this layout the
         address, byte, and text field components are arranged in that order and
         printed on the same line. This is the default layout.

         The implementation of this layout is straightforward and doesn't require
         changes to settings specified by unrelated options. The --narrow option
         can be used to request the other supported layout.

 SELECTORS
 =========

 All background and foreground options expect to find a <selector> in their argument
 that picks all the bytes targeted by that option. The <selector> consists of one or
 more space separated tokens that can be integers, integer ranges, character classes,
 or raw strings (that use a slightly modified notation borrowed from Rust).

 A <selector> that starts with an optional base prefix and is followed by tokens that
 are completely enclosed in a single set of parentheses picks the base that's used to
 evaluate every integer and integer range token in <selector>. For example,

     0x(token1 token2 token3 token4 ...)

 is valid syntax that uses "0x" to pick the base used to evaluate every number in the
 tokens that are enclosed in parentheses. A base prefix that's "0x" or "0X" means all
 numbers are hex, "0" means they're all octal, and no base prefix means the numbers
 are all decimal. If a base is set using this syntax, every character that appears in
 every number in the tokens must be a valid digit in that base.

 Any of the following tokens are recognized in a <selector>:

     Integer
         Whenever a <selector> has set a base, using the syntax described above, all
         characters in every integer token in that <selector> must be digits in that
         base. Otherwise C-style syntax is used, so hex integers start with "0x" or
         "0X", octal integers start with "0", and decimal integers always start with
         a nonzero decimal digit. Integers that don't represent a byte are ignored.

     Integer Range
         A pair of integer tokens separated by '-' represents a closed interval that
         extends from the left end point to the right end point. Both end points of
         an integer range must be written in the same base. All rules that apply to
         integer tokens apply to both end points. Any part of an integer range that
         doesn't represent a byte is ignored.

     Character Class
         A character class uses a short, familiar lowercase name to select a group
         of bytes. Those names must be bracketed by "[:" and ":]" in the <selector>
         to be recognized as a character class. The 15 character classes that are
         allowed in a <selector> are:

             [:alnum:]      [:digit:]      [:punct:]
             [:alpha:]      [:graph:]      [:space:]
             [:blank:]      [:lower:]      [:upper:]
             [:cntrl:]      [:print:]      [:xdigit:]

             [:ascii:]      [:latin1:]     [:all:]

         The first four rows are the 12 character classes that are defined in the
         POSIX standard. They should be familiar because they're supported by most
         regular expression implementations. The last row are 3 character classes
         that we support because they seem like a convenient way to select familiar
         (or otherwise obvious) blocks of contiguous bytes.

     Raw String
         A modified version of Rust's raw string literal can be used as a token in a
         <selector>. They start with a prefix that's the letter 'r', zero or more '#'
         characters, and a single or double quote, and they always end with a suffix
         that matches the quote and the number of '#' characters used in the prefix.
         For example,

               r"aeiouAEIOU"
               r'aeiouAEIOU'
              r#'aeiouAEIOU'#
             r##"aeiouAEIOU"##

         are raw string tokens that select all the bytes that represent vowels. Any
         character, except null, can appear in a raw string. The selected bytes are
         the Unicode code points of the characters in the string that are less than
         256.

         Two quoting styles are supported because those quote delimiters have to be
         protected from your shell on the command line. It's an approach that gives
         you some flexibility when you use these tokens.


 A <selector> can contain one or more of these tokens, so that means there are lots
 of equivalent ways to select bytes. For example, the command line options

     --text-foreground="bright-red:    r'aeiou@0123456789'"
     --text-foreground="bright-red:    r'aeiou'         r'@' r'0123456789'"
     --text-foreground="bright-red:    r'aeiou'         r'@' [:digit:]"
     --text-foreground="bright-red:    r'aeiou'         0x40  0x30-0x39"
     --text-foreground="bright-red: 0x(r'aeiou'           40    30-39)"
     --text-foreground="bright-red: 0x(61 65 69 6F 75     40    30-39)"

 all select exactly the same bytes, namely the lowercase vowels, the '@' character,
 and the decimal digits, and arrange for "bright-red" to be their foreground color
 whenever any of them are displayed in the text field.

 DEBUGGING
 =========

 Even though the program's debugging support is officially undocumented, there are
 a few debug options that users might occasionally be interested in. The three that
 stand out can be added individually

     bytedump-perl --debug=settings --debug=bytemap --debug=textmap ...

 or in a comma separated list

     bytedump-perl --debug=settings,bytemap,textmap ...

 to any of the example command lines in the next section. Debugging output goes to
 standard error, so it can easily be separated from the generated dump. Organization
 of the debugging output is controlled internally by the program and does not depend
 the command line ordering of the debug options.

 EXAMPLES
 ========

 If you run the program without any command line options, as in

     bytedump-perl file

 you get a dump of file using the program's default settings. It's not a dump that
 xxd can duplicate, because the addresses won't exactly match and there aren't xxd
 options that change how it displays addresses (always 8 digit, 0 padded, lowercase
 hex numbers). However, options can control the way this program displays addresses,
 so if you run

     bytedump-perl --addr=xxd file

 or equivalently

     bytedump-perl --addr=hex:08 file

 you get a dump that should exactly match the output that

     xxd -c16 -g1 file

 generates.

 There are options that give you quite a bit of control over the address, byte, and
 text fields in a dump. For example,

     bytedump-perl --addr=decimal --byte=HEX --text=caret file

 prints decimal addresses, uppercase hex bytes, and uses caret notation to represent
 bytes that are displayed in the text field. All three fields will be displayed next
 to each other on a line, but add the --narrow option to the command line

     bytedump-perl --narrow --addr=decimal --byte=HEX --text=caret file

 and the layout changes. The text field prints on a line by itself and everything is
 adjusted, by stretching and translation, so every byte displayed in the byte field
 and its representation in the text field end up in the same column.

 Any of the fields can be hidden by setting them to empty, so

     bytedump-perl --addr=decimal --byte=binary --text=empty file

 prints decimal addresses, binary (base 2) bytes, and hides the text field, while

     bytedump-perl --addr=empty --byte=binary --text=empty file

 just prints the binary (base 2) representation of the bytes. Hiding both the byte
 and text fields doesn't make sense and will result in an error.

 SEE ALSO
 ========

 ascii(7), hexdump(1), iso_8859-1(7), perl(1), od(1), xxd(1)

