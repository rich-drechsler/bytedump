/*
 * Copyright (C) 2026 Richard L. Drechsler (https://github.com/rich-drechsler/bytedump)
 * SPDX-License-Identifier: MIT
 *
 * Purpose-built POSIX ERE (REG_EXTENDED) matching and compiled-pattern caching
 * for the C implementation of bytedump.
 *
 * Source Guide:
 *
 *   Pattern Cache      - Static table of compiled regex_t pointers so each
 *                        distinct regular expression is compiled at most once.
 *   Public Functions   - Lifecycle, matching, and 0-based capture-group access.
 *   Private Functions  - Cache lookup and on-demand regcomp() compilation.
 */

#define _POSIX_C_SOURCE 200809L

#include <regex.h>
#include <stdlib.h>
#include <string.h>

#include "regex_manager.h"
#include "util.h"

///////////////////////////////////
//
// Pattern Cache
//
///////////////////////////////////

typedef struct {
    char *pattern;
    regex_t *compiled;
} RegexCacheEntry;

//
// Each regex_t is allocated individually on the heap rather than stored by
// value in regex_cache so its address never changes when regex_cache grows.
// As with the rest of the C implementation, cached patterns live for the
// lifetime of the process and are reclaimed by the OS on exit.
//

static RegexCacheEntry *regex_cache = NULL;
static size_t regex_cache_capacity = 0;
static size_t regex_cache_count = 0;

static const regex_t *
get_compiled_regex(const char *pattern);

///////////////////////////////////
//
// Public Functions
//
///////////////////////////////////

void
regex_free(RegexManager *manager) {

    size_t index;

    //
    // Releases any capture-group strings held from the last successful match
    // and resets manager so it can be safely reused or discarded.
    //

    if (manager != NULL) {
        if (manager->groups != NULL) {
            for (index = 0; index < manager->group_count; index++) {
                free(manager->groups[index]);
            }
            free(manager->groups);
            manager->groups = NULL;
        }
        manager->group_count = 0;
    }
}


const char *
regex_group(const RegexManager *manager, size_t index) {

    const char *group;

    //
    // Returns the captured substring at index from the most recent successful
    // regex_matched() call on manager, or NULL if index is out of bounds or
    // corresponds to an optional subexpression that did not participate in the
    // match.
    //

    group = NULL;
    if (manager != NULL && manager->groups != NULL && index < manager->group_count) {
        group = manager->groups[index];
    }

    return(group);
}


void
regex_init(RegexManager *manager) {

    //
    // Initializes a stack- or heap-allocated RegexManager before first use.
    //

    if (manager != NULL) {
        manager->groups = NULL;
        manager->group_count = 0;
    }
}


bool
regex_matched(RegexManager *manager, const char *target, const char *pattern) {

    const regex_t *compiled;
    regmatch_t *matches;
    char **new_groups;
    size_t group_total;
    size_t index;
    size_t match_length;
    int status;
    bool matched;

    //
    // Matches target against pattern using POSIX Extended Regular Expressions
    // (REG_EXTENDED, without REG_NEWLINE so '.' matches every byte except NUL,
    // matching Bash's [[ ... =~ ... ]] behavior on raw strings).
    //
    // NOTE - new_groups is allocated and populated before releasing manager's
    // previous capture groups so callers that pass regex_group(manager, ...)
    // directly back as target in an immediately following regex_matched() call
    // never read freed memory during regexec().
    //

    matched = false;
    if (manager != NULL) {
        if (target != NULL && pattern != NULL) {
            compiled = get_compiled_regex(pattern);
            group_total = compiled->re_nsub + 1;
            matches = xcalloc(group_total, sizeof(*matches));
            status = regexec(compiled, target, group_total, matches, 0);
            if (status == 0) {
                new_groups = xcalloc(group_total, sizeof(*new_groups));
                for (index = 0; index < group_total; index++) {
                    if (matches[index].rm_so >= 0 && matches[index].rm_eo >= matches[index].rm_so) {
                        match_length = (size_t)(matches[index].rm_eo - matches[index].rm_so);
                        new_groups[index] = xstrndup(target + matches[index].rm_so, match_length);
                    } else {
                        new_groups[index] = NULL;
                    }
                }
                regex_free(manager);
                manager->groups = new_groups;
                manager->group_count = group_total;
                matched = true;
            } else {
                regex_free(manager);
            }
            free(matches);
        } else {
            regex_free(manager);
        }
    }

    return(matched);
}

///////////////////////////////////
//
// Private Functions
//
///////////////////////////////////

static const regex_t *
get_compiled_regex(const char *pattern) {

    char error_buffer[256];
    regex_t *compiled;
    size_t index;
    size_t new_capacity;
    int status;

    //
    // Looks up pattern in regex_cache and compiles it via regcomp() on a cache
    // miss. Any regular expression syntax failure indicates a bug in the
    // program's hardcoded patterns (or dynamic raw-string delimiter assembly)
    // and terminates via internal_error().
    //

    compiled = NULL;
    for (index = 0; index < regex_cache_count; index++) {
        if (strcmp(regex_cache[index].pattern, pattern) == 0) {
            compiled = regex_cache[index].compiled;
            break;
        }
    }

    if (compiled == NULL) {
        compiled = xmalloc(sizeof(*compiled));
        status = regcomp(compiled, pattern, REG_EXTENDED);
        if (status != 0) {
            regerror(status, compiled, error_buffer, sizeof(error_buffer));
            free(compiled);
            internal_error("failed to compile regular expression %s: %s", delimit(pattern), error_buffer);
        }

        if (regex_cache_count >= regex_cache_capacity) {
            new_capacity = (regex_cache_capacity > 0) ? (regex_cache_capacity * 2) : 32;
            regex_cache = xrealloc(regex_cache, new_capacity * sizeof(*regex_cache));
            regex_cache_capacity = new_capacity;
        }

        regex_cache[regex_cache_count].pattern = xstrdup(pattern);
        regex_cache[regex_cache_count].compiled = compiled;
        regex_cache_count++;
    }

    return(compiled);
}
