# Licensing your plug-in

What you may ship, and under which terms. This is practical guidance, not legal advice.

## Your plug-in

Your plug-in is yours: release it under any licence you choose, open or closed, free or paid. The standard asks
nothing of its licence, and hosts load plug-ins whatever their licence.

## What you build on

| Part | Licence | What it asks of you |
|---|---|---|
| `include/sixteen/screen.h`, `screen-v1.h` | MIT | keep the copyright notice and licence text with copies |
| CLAP headers (`third_party/clap`) | MIT | the same |
| the template (`template/`) | MIT | the same, if your plug-in keeps code from it |
| libstdc++ and libgcc, linked into your `.clap` | GPL version 3 with the GCC Runtime Library Exception | nothing, for a plug-in compiled with GCC in the ordinary way |
| glibc, libm and the other C libraries | LGPL, already on the unit | link them dynamically, as the toolchain does; never link glibc statically |

MIT lets you use these files in a closed plug-in too. Put the notices in your release ZIP's `LICENSES.txt`, as the
template's `release-docs/LICENSES.txt` does for the template, CLAP and the two screen headers. `screen-v1.h` is under
this repository's notice, the same as the template's: keep that notice as long as you compile `screen-v1.h` in, even
if you replace all of the template's code. The CLAP and `screen.h` notices stay as long as you compile with those
headers. The few glibc objects linked into the `.clap` itself (`crti.o`, `crtn.o` and what it needs of
`libc_nonshared.a`) carry glibc's exception for linking them into other programs: nothing to ship for them.

Notices go with each copy that is handed out, so they belong in the download, not necessarily on the stick. Whoever passes
your plug-in on, such as a program that bundles it, puts them in its own download too.

## Fonts and art

- **Your own** drawings, icons and fonts are simplest. The template's 5 x 7 font was drawn for it and is MIT like the
  rest.
- **Fonts under the SIL Open Font License (OFL)** may be embedded in a plug-in, closed or open. Ship the OFL text and
  the font's copyright notice in `LICENSES.txt`. If you modify the font (subsetting can count as modifying), check
  whether it has Reserved Font Names: a modified font may not use them.
- **Other art** only when its licence allows shipping it in software, and with whatever notice it asks for.
- **No brand names or logos** of other companies on your page or in plug-in and preset names, and do not copy the
  look or art of the host app or the device.

## Code from other projects

- Code under permissive licences such as MIT, BSD or zlib can go into a plug-in of any licence, with its notices.
  Read other licences, such as Apache 2.0, for their own conditions.
- Code under the GPL or AGPL (including host apps under those licences) only if your plug-in is released under a
  licence those allow, which in practice means the GPL or AGPL itself, with its source. Do not copy such code into a
  closed or MIT plug-in. Everything a plug-in needs from a host is in SPEC.md and the MIT headers of this repository,
  so there is no need to.
- Do not ship anything taken from the unit's firmware or from disassembled software.

## Checklist

- [ ] `LICENSES.txt` in every download that holds the binary, with your plug-in's own licence first.
- [ ] The notices of CLAP and `screen.h`, this repository's notice if you kept template code or compile `screen-v1.h`
  in, and the notices of every font, library and piece of art.
- [ ] No code from projects whose licence does not allow your plug-in's licence.
