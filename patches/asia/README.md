# Asia release (BCAS-20071): how patches/lifted-code-asia.patch is made

The Asia disc is an earlier build of the game than the USA one (January 2009 against late 2009): about 45% of
its functions are identical to the US ones, the rest are the same source with moved addresses, other TOC /
struct offsets and register allocation, sometimes changed logic. So the EU route (tools/port_patch_eu.py, one
automatic pass) is not enough: `lifted-code-asia.patch` = an automatic port + hand ports on top.

Files here:
- `funcs.json` — US function -> Asia function, from `tools/fmatch.py` (and a few `manual` entries with the reason).
- `manual.patch` — the hand ports (docs/REGION_PORTS.md is the brief they were made with), as a diff of the
  automatic output against the final tree.

Address pairs the map cannot give (pass to `--addr`):
`019D3BAC=01A20814 019C448C=01A110F4 019B5040=01A01CA8 018C8DB4=0190A710` (the three TOC bases, the step float).

Regenerating after `lifted-code.patch` changes:
1. An UNPATCHED Asia lift (setup steps 1-4 on the Asia disc) and a US lift with the current patch applied.
2. `tools/us2eu_map.py build <US EBOOT.elf> <Asia EBOOT.elf> <US out/EBOOT.functions.json> -o us2asia.json`
3. `tools/port_patch_region.py patches/lifted-code.patch <Asia port> us2asia.json --us-port <US patched port>
   -o auto.patch --partial --funcs patches/asia/funcs.json --addr <pairs above>`; new rejects (auto.patch.rejects)
   are ported by hand; every hunk in auto.patch.placed that landed in a non-identical function is reviewed.
4. Apply auto.patch to a copy of the lift, then `manual.patch` (fix what no longer applies), edit, and write the
   final patch as the diff of the unpatched lift and that tree (tools/mkpatch_lift.py: difflib per file,
   LF line endings, `diff -ruN a/<rel> b/<rel>` headers).

Not ported on Asia (yet): co-op (its session-key functions changed), menu pointing (hard-off, shelved anyway). The address map (us2eu_map) is wrong in places for Asia (e.g. func_0020DC58, the menu / message
manager globals): data addresses were derived from TOC anchors in matching code instead.

## What the USA patch gained since: tools/carry_patch.py (NOTES fix 486)

The recipe above made the first version. Later additions to `patches/lifted-code.patch` are carried over function by function:

1. Fresh lifts of the USA disc and of this one (setup steps 1-4), each also with its patch of today, and a USA lift with the
   `lifted-code.patch` that this disc's patch is made from (the first line of the patch names its sha256; `git log -- patches/lifted-code.patch`).
2. `tools/carry_patch.py asia --elfs <folder with us.elf and asia.elf> --functions <USA out/EBOOT.functions.json> --us-old <USA lift, that
   older patch> --us-new <USA lift, today's patch> --patched <this disc's lift with its patch> --out <new folder> --begin func_0001B8D0 func_001E80F8 func_0034E338 func_01666594`
3. `tools/mkpatch_lift.py <fresh lift of this disc> <new folder> patches/lifted-code-asia.patch "<first line, with today's sha256>"`
4. `tools/disc_check.py <folder with the programs>` checks the addresses in `project/ds_disc.h`.
5. A build and a run with the comparisons on: `DES_BREAK_NATIVE=2 DES_DRAW_NATIVE=2 DES_PHYS_NATIVE=2 DES_PHYS_MOPP=2 DES_FX_NATIVE=2
   DES_FX_SPU=2 DES_DISPQ_BATCH=1 DES_DISPQ_FAST=2 SYNTH2_RESAMPLE_CHECK=1 SYNTH2_MIX_CHECK=1 SYNTH2_DECODE_CHECK=1 SYNTH2_RAMP_CHECK=1`;
   no line may count a difference.

On this disc some functions are other code than in the USA program and are refused by the tool ("NO"). Their hooks were put in by hand, each
after the native part had been run against this disc's own lifted function (NOTES fix 486): the bone palette, the bones of a pose, the shader
constants, the box against the view, sine and cosine, the clone set-up of a broken object, HighGraphics' billboards, the test level's
sounds, the SPU images 1 to 5 (dispatcher and particles) and the synth2 resampler of image 10 (fix 143; other registers there;
`SYNTH2_RESAMPLE_CHECK=1` compares it in the game, `SYNTH2_RESAMPLE=0` turns it off). `--patched` has them already, so only what is new comes up again.
