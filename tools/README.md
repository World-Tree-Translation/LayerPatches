# Tools for patch authors

`layerpack` turns your files into a package that LayerPatches can install. It is one program: no installation, no Python, nothing else to download. Its source code is in [`layerpack`](layerpack/).

It works on Windows, Linux and macOS. On Windows, write `layerpack.exe` where this page says `layerpack`. If you prefer not to type commands, start the program with a double click: it asks the same things one by one, and you can drop files and folders on its window.

1. [Before you start](#1-before-you-start)
2. [Example A: from a LayeredFS folder](#2-example-a-from-a-layeredfs-folder)
3. [Example B: from an existing patch, on top of another one](#3-example-b-from-an-existing-patch-on-top-of-another-one)
4. [Test it on a console](#4-test-it-on-a-console)
5. [Publish a new version](#5-publish-a-new-version)
6. [When the patch you build on is updated](#6-when-the-patch-you-build-on-is-updated)
7. [Add your patch to the online catalog](#7-add-your-patch-to-the-online-catalog)
8. [What is in a package](#8-what-is-in-a-package)
9. [Messages and what to do](#9-messages-and-what-to-do)
10. [Build the program](#10-build-the-program)

## 1. Before you start

You need three things.

**The program.** [Build it](#10-build-the-program), or take `layerpack.exe` from the [releases](https://github.com/World-Tree-Translation/LayerPatches/releases) when one is attached.

**The original game, decrypted.** Use your own copy, dumped with GodMode9. A game taken directly from the SD card is encrypted and cannot be read. It can be a `.cia`, `.3ds` or `.cxi` file, or a folder where you extracted it. The folder must look like this:

```
game/
  romfs/...
  exefs/code.bin      only needed if a patch changes the code; must be decompressed
```

layerpack only reads the game. It uses it to store the differences instead of the files themselves, so your package stays small and does not contain the game.

**Your modified files**, in one of these two layouts. Both work as they are:

```
MyPatch/                              MyPatch/
  README.md      (optional)             romfs/...
  LICENSE        (optional)             code.ips       (optional)
  logo.png       (optional)
  luma/titles/0004000000199200/
    romfs/...
    code.ips     (optional)
```

Prefer the first one: `README.md`, `LICENSE` and `logo.png` are only picked up there, next to `luma`. The app shows the README when the player presses X. The logo must be a PNG of 64×64 pixels and 16 KB at most.

You do not have to sort your files. If the folder also contains files identical to the original, they are left out.

## 2. Example A: from a LayeredFS folder

You have a patch that players copy by hand to `sd:/luma/titles/<title ID>/`, and it only needs the original game.

```
layerpack make --game game.cia --from MyPatch --id my-patch --name "My patch" --version 1.0 --author "Your name" --description "What it does, in one or two sentences." my-patch-1.0.zip
```

| Option | Meaning |
|---|---|
| `--game` | the original game |
| `--from` | your folder |
| `--id` | short name used by the app to recognise your patch: `a-z`, `0-9`, `.`, `-`, `_`. **Never change it afterwards** |
| `--name` | name shown to players |
| `--version` | digits and dots, such as `1.0` or `1.2.1`, so that the app can offer updates |
| `--author`, `--description` | optional, shown in the app |
| `--title-id` | only needed when neither the game file nor your folder tells which game it is |

The result, for a folder with two changed files, one new file and one unchanged file:

```
2 files stored as differences, 1 whole, 1 left out because they are unchanged
my-patch 1.0: 3 files, 2 of them stored as differences. All of them were rebuilt and checked.
Written: my-patch-1.0.zip
```

The last step is a real check: every file was rebuilt from the package and the game, as the console does, and compared with yours.

How your files are stored:

- Files that you changed are stored as differences. Files that you did not change are left out.
- Files that are too different, or too large for the console to patch (16 MB), are stored whole.
- The complete code of the game (`code.bin`) is never stored: its differences become `code.bps`, or `code.ips` for an add-on.

## 3. Example B: from an existing patch, on top of another one

You have a patch that is already published, and it is meant to be used together with another one: for example English voices for Dragon Quest XI, on top of the English translation. Your package is then an **add-on**. Players can turn it off and get the other patch back exactly as it was. Add-ons need LayerPatches 1.8.1 or later.

1. Download the archive of the existing patch and extract it. You should find a `luma/titles/<title ID>/` folder, or directly `romfs`.
2. Download the LayerPatches package of the patch it adds to, here `dqxi-en-v1.1.zip`. **Do not extract it.**
3. Run `make` with `--base`:

```
layerpack make --game game.cia --base dqxi-en-v1.1.zip --from EnglishVoices --id dqxi-en-voices --name "English voices" --version 1.1 --author "Your name" dqxi-en-voices-1.1.zip
```

Files that the translation also changes are compared with those of the translation, not with those of the game. Your files must therefore already contain its changes: if you started from the Japanese files, copy the file of the translation first and redo your change on it. Otherwise your add-on would bring the Japanese text back.

For the code, an add-on uses `code.ips`, applied after the code of the other patch. If you only have a complete modified `code.bin`, made from the code of the other patch, put it in the folder: layerpack writes the `code.ips` for you. If your `code.ips` makes the code larger, keep your `exheader.bin` next to it. Such a patch needs Luma3DS 13.5, and the package says so by itself.

### Other kinds of existing patches

| You have | Do this first |
|---|---|
| an xdelta or similar patch for a `.cia` or `.3ds` | apply it, extract the modified game, and give the extracted folder to `--from`: unchanged files are left out. This tool does not handle icons, banners and manuals |
| a LayeredFS folder for Citra or Azahar | keep `romfs` and the code patch, and rename `code.ips` or `code.bin` if needed so that it sits next to `romfs` |
| a package for LayerPatches | start again from the folder it was made from; a package cannot be given to `--from` |

## 4. Test it on a console

1. Run the check once more, which is also useful on a package made by someone else. Leave out `--base` if it is not an add-on:

```
layerpack check --game game.cia --base dqxi-en-v1.1.zip dqxi-en-voices-1.1.zip
```

2. Copy the zip to `sd:/layerpatches/`. For an add-on, install the patch it adds to first.
3. Start LayerPatches, select your patch, press A and install it.
4. Play: load a save, open the menus, and go through the parts that you changed.

layerpack proves that the files are rebuilt correctly. It cannot tell whether the game runs well with them.

## 5. Publish a new version

Change your files, then run the same `make` command with the same `--id` and a higher `--version`. The app offers the update and removes the files that are no longer used.

## 6. When the patch you build on is updated

An add-on only accepts the versions it was made for. When the other patch gets a new version, try this:

```
layerpack rebase --game game.cia --old-base dqxi-en-v1.1.zip --new-base dqxi-en-v1.2.zip dqxi-en-voices-1.1.zip dqxi-en-voices-1.1-new.zip
```

- **No conflict**: the new package works with both versions, and lists them. This means that both patches never change the same bytes. It does not prove that the game runs well: test it on a console, then publish it.
- **Conflicts**: nothing is written. The files changed by both patches are listed, and saved in `dqxi-en-voices-1.1-new.zip.conflicts` in three versions: `old-base`, `new-base` and `addon`. Redo your change on the `new-base` file, put the result in your folder, then run `make` with `--base dqxi-en-v1.2.zip`. This package only works with the new version, so keep the previous one available for players who have not updated.

## 7. Add your patch to the online catalog

Players can install the patches of the catalog directly from their console. The catalog is signed, so only the maintainers can change it. To ask for yours:

1. Upload your zip somewhere with a **direct `https://` link**, such as a GitHub release. The link must give the zip itself, not a web page.
2. [Open an issue on the LayerPatches GitHub](https://github.com/World-Tree-Translation/LayerPatches/issues/new?template=add-to-catalog.yml) and fill in the form "Add a patch to the catalog".

The form asks for:

| Information | Example |
|---|---|
| Direct link to the zip | `https://github.com/you/your-patch/releases/download/v1.1/dqxi-en-voices-1.1.zip` |
| SHA-256 of the zip | see below |
| Id and version, as in the package | `dqxi-en-voices`, `1.1` |
| Name, author and short description | what players will read |
| Game and title ID | Dragon Quest XI, `0004000000199200` |
| Game region, version and update | Japanese, without update |
| For an add-on: the patch it needs, and its versions | `dqxi-en`, `1.1` |
| Files of the game stored whole, if any | the list printed by `layerpack check` |
| What you tested | console, Luma3DS version, what you played |
| Page of your project | where players can read more and report problems |

To get the SHA-256: `certutil -hashfile my-patch-1.0.zip SHA256` on Windows, `sha256sum my-patch-1.0.zip` on Linux, `shasum -a 256 my-patch-1.0.zip` on macOS.

Before you open the issue:

- **Never replace the file behind the link.** The app refuses a download whose size or SHA-256 changed. For a new version, upload a new file with a new name and open a new issue.
- **Do not include the game.** A normal package that carries data of the original game is refused. For an add-on, files of the game stored whole are examined one by one, so explain why they are needed.
- The version must be digits and dots only.
- Only submit your own work, or work that you have permission to share.

You do not need the catalog to share your patch: players can also copy the zip to `sd:/layerpatches/`.

## 8. What is in a package

A package is a normal zip:

```
patch.json              who, what, which game
README.md, logo.png     shown by the app, not installed
code.ips or code.bps    changes to the code
romfs/a/file.bin.bps    differences with the original file
romfs/a/new_file.bin    file stored whole
```

`patch.json` is written by layerpack. For an add-on it looks like this:

```json
{
 "format": 2,
 "title_id": "0004000000199200",
 "id": "dqxi-en-voices",
 "name": "English voices",
 "version": "1.1",
 "author": "Your name",
 "requires": {
  "id": "dqxi-en",
  "versions": [
   { "version": "1.1", "code_crc": 2130907069 }
  ]
 },
 "min_luma": "13.5"
}
```

`requires` names the patch it adds to and the versions it accepts. `code_crc` identifies the code of that version, and is only there when the add-on changes the code. Do not edit these values by hand.

Limits of the console: 20,000 files, 2 GB once installed, and 16 MB for a file stored as differences. Larger files are stored whole.

Not supported: icons, banners, manuals, and files of the game whose name ends in `.bps`.

## 9. Messages and what to do

| Message | Meaning |
|---|---|
| `nothing differs from the game` | every file in your folder is identical to the original: check `--from` |
| `has neither a romfs folder, nor code.ips, nor luma/titles` | `--from` points one level too high or too low |
| `unknown title: give --title-id` | add `--title-id` with the 16 digits of the game |
| `replaces a file of the game: …` | this file is stored whole, because it is too large or too different: check that you may share it |
| `is left out: Luma3DS does not read it, or this tool does not handle it` | the file is not in the package; harmless for notes or save files |
| `code.bps cannot be combined with the one of …` | an add-on must use `code.ips`, or a complete `code.bin` |
| `this add-on does not accept … yet` | use `rebase` (section 6) |
| `made for another version of this file` | the package was made from another version of the game or of the other patch |
| `already exists` | layerpack never overwrites a package: choose another name or delete the old one |

## 10. Build the program

A C compiler, make and zlib are enough:

```
cd layerpack
make
make test
```

On Windows, install [MSYS2](https://www.msys2.org), open its **UCRT64** window, and install what is needed first:

```
pacman -S make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-zlib
```

The `layerpack.exe` that you get works alone: you can give it to someone who has not installed MSYS2. `make test` also needs Python 3.

## Need help?

If something is not clear or does not work, [open an issue](https://github.com/World-Tree-Translation/LayerPatches/issues) with the command you used and everything it printed.
