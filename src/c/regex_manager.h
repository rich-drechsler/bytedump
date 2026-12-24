/*
 * Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)
 * SPDX-License-Identifier: MIT
 *
 * Lean regular expression wrapper built on POSIX <regex.h> (REG_EXTENDED) to
 * mirror the match-and-capture workflow used in the Bash, Java, and Python
 * implementations of bytedump.
 *
 * Compiled regex_t patterns are cached internally by regex_manager.c on first
 * use, while each RegexManager struct holds the 0-based capture groups from its
 * most recent regex_matched() call (group 0 is the full match; groups 1..N are
 * parenthesized subexpressions, or NULL for optional groups that did not
 * participate in the match).
 */

#ifndef BYTEDUMP_REGEX_MANAGER_H
#define BYTEDUMP_REGEX_MANAGER_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char **groups;
    size_t group_count;
} RegexManager;

void
regex_free(RegexManager *manager);

const char *
regex_group(const RegexManager *manager, size_t index);

void
regex_init(RegexManager *manager);

bool
regex_matched(RegexManager *manager, const char *target, const char *pattern);

#endif