# Translations

A folder here with a `translation.json` is a translation the launcher offers under **Language**. The format is
described at the top of `translations.py`; `arabic/` is the example.

A translation takes the place of the disc's English text (Japanese on the Japanese disc). It is built from the
player's own game files at the first Play and the originals are kept in `game/<backup>`; choosing another language puts
them back. Never commit game files or the game's own text here.

| disc | text replaced | fonts replaced |
|---|---|---|
| USA | `MSG/NA_ENGLISH` | `FONT/NA_ENGLISH` |
| Europe | `MSG/UK_ENGLISH` | `FONT/EU` |
| Asia | `MSG/ASIA_ENGLISH` | `FONT/ASIA_ENGLISH` |
| Japan | `MSG` | `FONT` |

(`gamefiles.py`. The European disc also has a `NA_ENGLISH` folder; the game does not read it there.)

## Choosing and testing one on the European disc

1. In the launcher, set **Language** to the translation, for example **العربية (Arabic)**, and press Play. The first
   time, building it takes a few minutes, longer with a translated opening movie; the messages say `European disc: text in MSG/UK_ENGLISH`.
   Without the launcher: `.venv\Scripts\python translations\translations.py apply ar`, then start the game with
   `PS3_LANG=en`. With `PS3_LANG` not set the game uses the language of the PC, so on a French, German, Spanish or
   Italian system it would show the disc's own text in that language and not the translation.
2. Look at: the title screen; the title menu and every options page (labels on the right, nothing cut off); a new
   character's creation screens and the button help at the bottom; the HUD's hand labels and item names; the first
   messages on the ground and a few item descriptions; subtitles in the opening and the first conversation; the digits
   in the status screen; one death (the banner). Note each text that is wrong or cut off with a screenshot.
3. Set **Language** to French and play: the text is French again and the menus are left-aligned. Set it to English:
   the disc's English is back. `game\arabic_backup` is gone after either.

Eight strings stay English on the European disc: six the USA disc does not have and two button hints that name other
buttons there. So does the copyright line, and everything the translation leaves out on every disc. While Arabic is installed, the
European disc uses the USA letters, so accented letters (é, ü, ...) in a character's name are not drawn; on the
Japanese disc a few kana in names are not.

The Windows and Linux launchers have the Language list. The Mac app and Android do not: there, only the command in
step 1 is available, and it has not been tried on either.

## Checking a translation

    .venv\Scripts\python translations\check_translation.py translations\arabic
    .venv\Scripts\python translations\check_translation.py translations\arabic --game game

The first needs no game files (structure, ids, control codes). The second compares with the disc in `game`: the
`<?tags?>` and % codes of each string, ids, number of lines, and whether the fonts have every character. It changes
nothing. Exit code 0: no errors; 1: errors; 2: it could not check. With a translation installed in that folder it
stops (code 2): take it out first with `translations.py apply en`. It does not tell whether a text fits its box or reads well.

## Design note: an overlay in place of replaced files (not built)

Today installing a translation overwrites files in `game/` and keeps copies. An overlay would leave `game/` alone: the
built files go to `translations_built/<id>/<disc>/PS3_GAME/USRDIR/...`, the launcher passes the folder in one
variable, and the runtime's file open tries that folder first and `game/` second.

- For: switching language is instant, nothing has to be put back, repair and update 1.04 see only original files,
  two translations can stay built.
- To solve: the game opens the `.dcx` of a file when there is one, so existence checks, sizes and directory
  listings must go through the same lookup as opens, on every platform; `game_mods`, boss rush and the randomiser
  build hard-link copies of `game/` and edit text themselves, so the order must be fixed (mod, then boss rush or
  randomiser, then translation, then disc) and an edited text file must be built from the translated one; the built
  folder needs a stamp (disc, update, translation version) to be rebuilt after an update.
- Smallest first step: the lookup for reads under `MSG`, `FONT`, `MENU` and `MOVIE` only, off unless the variable is
  set, with the present installer writing to the new folder.
