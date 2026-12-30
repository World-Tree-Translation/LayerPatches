/* SPDX-License-Identifier: MIT */
#pragma once

struct options {
	const char *game; /* original game */
	const char *base; /* package that the patch adds to, or NULL */
	const char *from; /* make: folder of the modified files */
	const char *id, *name, *version, *author, *description;
	const char *title_id;
	const char *old_base, *new_base; /* rebase */
	const char *input, *output;
};

/* Each one returns the exit status. */
int cmd_make(const struct options *o);
int cmd_check(const struct options *o);
int cmd_rebase(const struct options *o);
