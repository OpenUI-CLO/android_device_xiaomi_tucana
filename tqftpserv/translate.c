/*
 * Copyright (c) 2019, Linaro Ltd.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 * this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors
 * may be used to endorse or promote products derived from this software without
 * specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "translate.h"

struct rfs_mapping {
	const char *prefix;
	const char *target;
	bool read_only;
};

static const struct rfs_mapping rfs_mappings[] = {
	{ "/readonly/firmware/",        "/vendor/firmware_mnt/",            true },
	{ "/readonly/vendor/firmware/", "/vendor/firmware/",                true },
	{ "/readwrite/",                "/mnt/vendor/persist/rfs/msm/mpss/", false },
	{ "/shared/",                   "/mnt/vendor/persist/rfs/shared/",   false },
	{ "/hlos/",                     "/mnt/vendor/persist/hlos_rfs/shared/", false },
};

static bool has_parent_traversal(const char *rel)
{
	const char *p = rel;

	while (*p) {
		if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0'))
			return true;
		while (*p && *p != '/')
			p++;
		while (*p == '/')
			p++;
	}
	return false;
}

static void mkdir_parents(const char *fullpath, size_t base_len)
{
	char tmp[PATH_MAX];
	char *p;

	if (strlen(fullpath) >= sizeof(tmp))
		return;
	strcpy(tmp, fullpath);

	for (p = tmp + base_len; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0700);
			*p = '/';
		}
	}
}

int translate_open(const char *path, int flags)
{
	char resolved[PATH_MAX];
	bool is_write = (flags & (O_WRONLY | O_RDWR | O_CREAT)) != 0;
	size_t i;

	if (!path || path[0] != '/') {
		fprintf(stderr, "[TQFTP] invalid path '%s', rejecting\n", path ? path : "(null)");
		errno = ENOENT;
		return -1;
	}

	for (i = 0; i < sizeof(rfs_mappings) / sizeof(rfs_mappings[0]); i++) {
		const struct rfs_mapping *m = &rfs_mappings[i];
		size_t plen = strlen(m->prefix);

		if (strncmp(path, m->prefix, plen) != 0)
			continue;

		const char *rel = path + plen;
		if (!*rel || has_parent_traversal(rel)) {
			fprintf(stderr, "[TQFTP] unsafe relative path '%s', rejecting\n", path);
			errno = EACCES;
			return -1;
		}

		if (m->read_only && is_write) {
			fprintf(stderr, "[TQFTP] write denied on read-only path '%s'\n", path);
			errno = EACCES;
			return -1;
		}

		int n = snprintf(resolved, sizeof(resolved), "%s%s", m->target, rel);
		if (n < 0 || (size_t)n >= sizeof(resolved)) {
			errno = ENAMETOOLONG;
			return -1;
		}

		if (is_write) {
			mkdir_parents(resolved, strlen(m->target));
			return open(resolved, flags | O_TRUNC, 0600);
		}
		return open(resolved, O_RDONLY);
	}

	fprintf(stderr, "[TQFTP] unmapped path '%s', rejecting\n", path);
	errno = ENOENT;
	return -1;
}
