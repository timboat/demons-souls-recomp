# Update 1.04 of the Asian and Japanese discs: how lifted-code-asia104.patch / -japan104.patch are made

The Asian (BCAS-20071) and Japanese (BCJS-30022) discs have one official update, 1.04 (June 2009; Sony's update
server still serves it, setup step 1 installs it with `tools/ps3_update.py`). Its EBOOT is not a patched disc
build: it is all but the **USA** build's code (about 99.5% of the code the same, the same SPURS job images, the
USA frame-skip function), while the disc builds are older (Dec 2008 / Jan 2009). So:

- `lifted-code-asia104.patch` = `patches/lifted-code.patch` (USA) carried to the Asia 1.04 lift, one automatic pass
  plus one line by hand;
- `lifted-code-japan104.patch` = that carried to the Japan 1.04 lift, one automatic pass (the two 1.04 EBOOTs differ
  in 143 small functions; all data and the TOC are at the same addresses, code moves by -0x78 after the first
  change).

Everything the USA patch does is in them -- including co-op and menu pointing, which are off on the disc releases -- but only what a test run shows works
can be called supported.

## Values

| | Asia 1.04 | Japan 1.04 |
|---|---|---|
| EBOOT.BIN sha256 | cfd4b824...a22a | e8d203c2...9e11 |
| EBOOT.elf sha256 | f230f7d8...be41 | bb0f6b39...2146 |
| TOC bases (USA 019B5040 / 019C448C / 019D3BAC) | 019B5058 / 019C44A4 / 019D3BC4 | the same |
| code end | 0x16bca1c | 0x16bc9a4 |
| SPURS jobs (file offsets) | 0x176CA00, 0x176CB80 | 0x176C980, 0x176CB00 |
| step float (USA 0x018C8DB4) | 0x018C8BF8 | the same |

## Recipe (Asia 1.04)

1. Unpatched lifts of the USA disc and the Asia 1.04 EBOOT (setup steps 1-4; a 1.04 lift needs the update
   installed, or `tools/ps3_update.py` + `tools/decrypt_self.py` by hand on the update's EBOOT.BIN), and a copy of the
   USA lift with `lifted-code.patch` applied.
2. `tools/us2eu_map.py build <US EBOOT.elf> <Asia 1.04 EBOOT.elf> <US port>/out/EBOOT.functions.json -o us2a104.json
   --eu-functions <1.04 port>/out/EBOOT.functions.json`
3. `tools/fmatch.py <US port, unpatched> <1.04 port> us2a104.json <every func_ in lifted-code.patch> func_0001B870
   func_00197890 func_00185530 func_000CBAE8 func_00280A08 -o funcs.json`, then pin what fmatch cannot decide (this
   folder's `funcs.json` has the result: `manual` entries, each with its reason). Functions near the start of the
   code (the step function func_0001B870 / func_0001B8D0) are refused by the map: 1.04 has 0x21D0 bytes less code
   before them; their 1.04 twins (func_000196A0 / func_00019700) have identical bodies.
4. `tools/port_patch_region.py patches/lifted-code.patch <1.04 port> us2a104.json --us-port <US patched port>
   -o auto.patch --partial --skip-generic --keep-comments --funcs patches/asia104/funcs.json --addr <the list below>`
   -> 226 of 227 hunks.
5. Apply auto.patch to a copy of the unpatched 1.04 lift; by hand, the one hunk the porter cannot place (its context
   starts with the blank line before the function and it adds a line inside it): in `func_0072EAD0` (USA
   func_0072D970, identical) after `PPU_MM_SNAP`, `if (des_pt_sound((uint32_t)ctx->gpr[3])) return;` (with
   the comment it has in the USA patch).
6. `tools/mkpatch_lift.py <unpatched 1.04 port> <patched copy> patches/lifted-code-asia104.patch "<header>"`.

`--addr` (USA=1.04), each checked from code or contents, not taken from the map alone:

    019B5040=019B5058 019C448C=019C44A4 019D3BAC=019D3BC4        the three TOC bases
    018C8DB4=018C8BF8                                            the step float (a load in the step function)
    01B485D8=01B48660 01B4B114=01B4B19C                          MSG MAN (fix 92) and menuMan (fix 89): the map
                                                                 says +0x80, code that reads them says +0x88
    001978F4=001959CC 001978F8=001959D0                          return addresses inside the auto-offline function
                                                                 (fix 76; its 1.04 twin func_00195968 is identical)
    00776C98=00777E20 00777C90=00778E18 00781658=007827E0        menu-pointing code addresses (map)
    01865C80=01865C80 018692C0=018692C0 01869FB8=01869FB8        menu-pointing vtables: found by their mapped
    0186A0C8=0186A0C8 0186A968=0186A968 0186AA58=0186AA58        contents, at the same address in 1.04 except
    0186AD48=0186AD48 0186BE58=0186BE58 0186EA48=0186EA48        the last one
    0186EF60=0186EF60 01883208=018831F0

The netmgr read of fix 76 (`r30 - 0x7F7C`, r30 = [TOC - 0x7C2C] in USA, [TOC - 0x7C30] in 1.04) keeps its offset:
the 1.04 callers of the same function read it the same way. Hunks in functions that are not identical between USA
and 1.04: only func_0079BA30 / func_0079CBB8, whose difference is its jump table's case addresses (relocated by the
lifter itself).

## Recipe (Japan 1.04)

`us2eu_map.py build <Asia 1.04 elf> <Japan 1.04 elf> ...` -> `fmatch.py` (`funcs_japan104.json`) ->
`port_patch_region.py patches/lifted-code-asia104.patch <Japan 1.04 port> a104toj104.json --us-port <Asia 1.04
patched port> --partial --skip-generic --keep-comments --funcs patches/asia104/funcs_japan104.json` -> 227 of 227,
no warnings, no --addr; every changed address moves by -0x78. Apply, then `mkpatch_lift.py`.

## The data

The update's USRDIR goes over the disc's files (`tools/ps3_update.py`; replaced disc files kept in
game/.disc_files). It is one package for both discs: on the Japanese disc its English / Korean / Chinese menu texts
are left out (that disc has no such folders). The update's map scripts are SDATA (.sdat) only; the installer also
writes them decrypted over the disc's plain .luabnd.dcx copies, which boss rush builds from (a disc .sdat decrypts
to exactly its plain copy, so the pair stays in step).

## What the USA patch gained since: tools/carry_patch.py (NOTES fix 486)

The recipe above made the first version. Later additions to `patches/lifted-code.patch` are carried over function by function:

1. Fresh lifts of the USA disc and of this one (setup steps 1-4), each also with its patch of today, and a USA lift with the
   `lifted-code.patch` that this disc's patch is made from (the first line of the patch names its sha256; `git log -- patches/lifted-code.patch`).
2. `tools/carry_patch.py asia104 --elfs <folder with us.elf and asia104.elf> --functions <USA out/EBOOT.functions.json> --us-old <USA lift, that
   older patch> --us-new <USA lift, today's patch> --patched <this disc's lift with its patch> --out <new folder>`
3. `tools/mkpatch_lift.py <fresh lift of this disc> <new folder> patches/lifted-code-asia104.patch "<first line, with today's sha256>"`
4. `tools/disc_check.py <folder with the programs>` checks the addresses in `project/ds_disc.h`.
5. A build and a run with the comparisons on: `DES_BREAK_NATIVE=2 DES_DRAW_NATIVE=2 DES_PHYS_NATIVE=2 DES_PHYS_MOPP=2 DES_FX_NATIVE=2
   DES_FX_SPU=2 DES_DISPQ_BATCH=1 DES_DISPQ_FAST=2 SYNTH2_RESAMPLE_CHECK=1 SYNTH2_MIX_CHECK=1 SYNTH2_DECODE_CHECK=1 SYNTH2_RAMP_CHECK=1`;
   no line may count a difference.

For Japan 1.04 the same with `japan104`.
