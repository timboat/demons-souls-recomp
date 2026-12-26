# Japan release (BCJS-30022): how patches/lifted-code-japan.patch is made

The Japan disc is a still earlier build than the Asia one (December 2008), but very close to it: 79,062 of the
79,510 code pieces of the Asia EBOOT are identical in the Japan one, the TOC section has the same layout (one
shift, -0x10268) and the 12 SPU images and both SPURS jobs are byte-identical. So the Japan patch is the Asia
patch (patches/lifted-code-asia.patch) carried over in one automatic pass, with no hand ports:

1. An UNPATCHED Japan lift (setup steps 1-4 on the Japan disc) and the Asia lift with lifted-code-asia.patch
   applied; the unpatched Asia lift for the function matches.
2. `tools/us2eu_map.py build <Asia EBOOT.elf> <Japan EBOOT.elf> <Asia port>/out/EBOOT.functions.json
   -o asia2japan.json --eu-functions <Japan port>/out/EBOOT.functions.json`
3. `tools/fmatch.py <Asia port (unpatched)> <Japan port> asia2japan.json <the func_ names in the Asia patch>
   -o funcs.json` (this folder's funcs.json)
4. `tools/port_patch_region.py patches/lifted-code-asia.patch <Japan port> asia2japan.json --us-port <Asia
   patched port> -o auto.patch --partial --skip-generic --keep-comments --funcs patches/japan/funcs.json
   --addr 01A01CA8=019F1A40 01A110F4=01A00E8C 01A20814=01A105AC 0190A710=018FA70C 01B95310=01B85060
   01B97E4C=01B87B9C`
   (the three TOC bases, the game-step float, and two bss globals the map puts 0x30 too high: the message
   manager of fix 92, [[TOC-0x75D4]-0x8000] as getFmg func_005CDE70 loads it, and menuMan of fix 89,
   [[TOC-0x72F4]-0x8000]; check any new bss address the same way, from the code that loads it). `--skip-generic`: the frame-skip hunks (fix 72) are already
   the Asia edit, so they port like the others; `--keep-comments`: address names inside comments stay as the
   Asia patch wrote them (they name Asia / US code), the code tokens are all mapped. Expect 226 of 226 hunks,
   no rejects, no warnings.
5. Apply auto.patch to a copy of the unpatched Japan lift and write the final patch with
   `tools/mkpatch_lift.py <unpatched Japan port> <patched copy> patches/lifted-code-japan.patch`.

Reviewed by hand (the only hunks in functions that are not identical between Asia and Japan):
- fix 80 (cutscene camera, Japan func_00603DB8): the Japan function allocates two temporaries differently, after
  the des_cut_decide hook; the values the blend hooks read (stack slots, vr4 / vr12 / vr2, f10) are the same.
- the Easy / god mode step hook's return address 0x00019948 (Asia 0x00019718): the enclosing function only moved
  (+0x230), its code is otherwise the same.

As on Asia, off on Japan: co-op, menu pointing. The disc has only Japanese text (MSG/ and FONT/
themselves, no English folder): boss rush adds its prompts in English, in the same slots (the first one,
10010700, holds an online-only notice on this disc and is replaced), and leaves the Nexial Binding's texts as
they are.

What the USA patch gained since then is carried over with `tools/carry_patch.py japan ...`: see patches/asia/README.md, last section.
