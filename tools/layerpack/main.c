// SPDX-License-Identifier: MIT
/*
 * layerpack: makes packages for LayerPatches.
 *
 * Without arguments it asks what it needs, so that it can be started with a
 * double click.
 */
#include "commands.h"
#include "util.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define ANSWER_LEN 1024

static const char USAGE[] =
	"layerpack makes packages for LayerPatches.\n"
	"\n"
	"  layerpack\n"
	"      asks every question\n"
	"  layerpack make --game GAME [--base PACKAGE] --from FOLDER --id ID --name NAME\n"
	"                 [--version V] [--author A] [--description D] [--title-id T] OUTPUT.zip\n"
	"      turns a folder of modified files into a package\n"
	"  layerpack check --game GAME [--base PACKAGE] PACKAGE.zip\n"
	"      rebuilds every file of a package, as the console does\n"
	"  layerpack rebase --game GAME --old-base PACKAGE --new-base PACKAGE IN.zip OUT.zip\n"
	"      makes an add-on accept a new version of its base\n"
	"\n"
	"GAME     the original game, decrypted: .cia, .3ds, .cxi, or an extracted folder\n"
	"         that contains romfs and exefs\n"
	"PACKAGE  an existing LayerPatches package that the new one adds to\n"
	"FOLDER   your files, laid out as in luma/titles/<title id>\n";

/* ----------------------------------------------------------- questions */

/*
 * Reads a line into `line`, of ANSWER_LEN bytes; drops the quotes added when a
 * file is dropped on a window. NULL: no answer to an optional question.
 */
static const char *ask(char *line, const char *question, bool optional)
{
	for (;;) {
		char *s = line, *end;

		printf("%s%s\n> ", question, optional ? " (Enter: none)" : "");
		fflush(stdout);
		if (!fgets(line, ANSWER_LEN, stdin))
			die("no answer");
		while (isspace((unsigned char)*s) || *s == '"' || *s == '\'')
			s++;
		end = s + strlen(s);
		while (end > s && (isspace((unsigned char)end[-1]) ||
				   end[-1] == '"' || end[-1] == '\''))
			*--end = 0;
		if (*s)
			return s;
		if (optional)
			return NULL;
	}
}

#define ASK_GAME "Original game, decrypted (.cia, .3ds, or extracted folder):"

static const char *ask_output(char *line)
{
	const char *path = ask(line, "Package to write (.zip):", false);

	if (is_file(path))
		die("%s already exists", path);
	return path;
}

static int guided_make(char (*line)[ANSWER_LEN])
{
	struct options o = { 0 };

	o.game = ask(line[0], ASK_GAME, false);
	o.base = ask(line[1],
		     "Package that your patch adds to, such as a translation:",
		     true);
	o.from = ask(
		line[2],
		"Folder of your files (it contains romfs, code.ips..., or luma):",
		false);
	o.name = ask(line[3], "Name of your patch:", false);
	o.id = ask(
		line[4],
		"Short id, never changed afterwards (a-z, 0-9, dash):", false);
	o.version = ask(line[5], "Version of your patch, such as 1.0:", true);
	o.author = ask(line[6], "Author:", true);
	o.description = ask(line[7], "Description:", true);
	o.output = ask_output(line[8]);
	return cmd_make(&o);
}

static int guided_check(char (*line)[ANSWER_LEN])
{
	struct options o = { 0 };

	o.game = ask(line[0], ASK_GAME, false);
	o.input = ask(line[1], "Your package:", false);
	o.base = ask(line[2], "Package that it adds to:", true);
	return cmd_check(&o);
}

static int guided_rebase(char (*line)[ANSWER_LEN])
{
	struct options o = { 0 };

	o.game = ask(line[0], ASK_GAME, false);
	o.input = ask(line[1], "Your package:", false);
	o.old_base =
		ask(line[2],
		    "Package that it adds to, in a version that it accepts:",
		    false);
	o.new_base =
		ask(line[3], "The same package, in the new version:", false);
	o.output = ask_output(line[4]);
	return cmd_rebase(&o);
}

static int guided(void)
{
	static char line[9][ANSWER_LEN];
	char answer[ANSWER_LEN];

	puts("layerpack makes packages for LayerPatches.\n"
	     "You can drop a file or a folder on this window instead of typing its path.\n\n"
	     "  1  Make a package from your modified files\n"
	     "  2  Check a package\n"
	     "  3  Check your package against a new version of the patch it adds to\n");
	for (;;) {
		const char *choice =
			ask(answer, "Your choice (1, 2 or 3):", false);

		if (!strcmp(choice, "1"))
			return guided_make(line);
		if (!strcmp(choice, "2"))
			return guided_check(line);
		if (!strcmp(choice, "3"))
			return guided_rebase(line);
	}
}

/* -------------------------------------------------------- command line */

struct option_name {
	const char *name;
	size_t offset; /* in struct options */
};

#define OPTION(text, field) { text, offsetof(struct options, field) }

static const struct option_name OPTIONS[] = {
	OPTION("--game", game),		OPTION("--base", base),
	OPTION("--from", from),		OPTION("--id", id),
	OPTION("--name", name),		OPTION("--version", version),
	OPTION("--author", author),	OPTION("--description", description),
	OPTION("--title-id", title_id), OPTION("--old-base", old_base),
	OPTION("--new-base", new_base),
};

static const char **find_option(struct options *o, const char *name)
{
	for (size_t i = 0; i < sizeof(OPTIONS) / sizeof(*OPTIONS); i++)
		if (!strcmp(name, OPTIONS[i].name))
			return (const char **)((char *)o + OPTIONS[i].offset);
	die("unknown option %s; run layerpack --help", name);
}

/* Fills `o`; returns the number of file names, stored in `files`. */
static int parse(struct options *o, int argc, char **argv, const char **files,
		 int max)
{
	int n = 0;

	for (int i = 0; i < argc; i++) {
		if (strncmp(argv[i], "--", 2)) {
			if (n == max)
				die("unexpected argument %s", argv[i]);
			files[n++] = argv[i];
			continue;
		}
		if (i + 1 == argc)
			die("%s needs a value", argv[i]);
		*find_option(o, argv[i]) = argv[i + 1];
		i++;
	}
	return n;
}

static void need(const char *value, const char *what)
{
	if (!value)
		die("%s is missing; run layerpack --help", what);
}

static void set_output(struct options *o, const char *path)
{
	need(path, "the package to write");
	if (is_file(path))
		die("%s already exists", path);
	o->output = path;
}

static int run(int argc, char **argv)
{
	const char *cmd = argv[1], *files[2] = { 0 };
	struct options o = { 0 };

	if (!strcmp(cmd, "--help") || !strcmp(cmd, "-h")) {
		fputs(USAGE, stdout);
		return 0;
	}
	parse(&o, argc - 2, argv + 2, files, !strcmp(cmd, "rebase") ? 2 : 1);
	need(o.game, "--game");
	if (!strcmp(cmd, "make")) {
		need(o.from, "--from");
		need(o.id, "--id");
		need(o.name, "--name");
		set_output(&o, files[0]);
		return cmd_make(&o);
	}
	o.input = files[0];
	need(o.input, "the package");
	if (!strcmp(cmd, "check"))
		return cmd_check(&o);
	if (!strcmp(cmd, "rebase")) {
		need(o.old_base, "--old-base");
		need(o.new_base, "--new-base");
		set_output(&o, files[1]);
		return cmd_rebase(&o);
	}
	die("unknown command %s; run layerpack --help", cmd);
}

/* Keeps the window open when the program was started with a double click. */
static void wait_for_enter(void)
{
	fflush(stdout);
	fputs("\nPress Enter to close.\n", stderr);
	getchar();
}

int main(int argc, char **argv)
{
	if (argc > 1)
		return run(argc, argv);
	atexit(wait_for_enter);
	return guided();
}
