# License

Copyright (c) 2026 **Zodiac Games** (Eray Bolat). All rights reserved.

This applies to the parts of this package written by Zodiac Games: the
`king_audio_engine` plugin source and binary, `sound_pool.nvgt`, the test suite
in `tests/`, the playground in `demo/`, the guides, and the tools that build
them.

You may use this package to build your own projects. You may not redistribute
it, sell it, or publish a modified version of it without written permission
from Zodiac Games.

This software is provided "as is", without warranty of any kind, express or
implied. In no event shall the author be liable for any claim, damages or other
liability arising from the use of this software.

---

## Third-party components

`king_audio_engine.dll` is built on three third-party libraries, and shipping
them carries obligations that are **not** covered by the terms above. They
belong to their own authors and are licensed on their own terms.

### FMOD Engine 2.03.12 — Firelight Technologies Pty Ltd

`lib/fmod.dll`, and the FMOD headers the plugin is compiled against.

FMOD is **not** free software and is not redistributed under the license above.
Firelight licenses it separately, and using it in your own product places
requirements on you, not on this package:

* **Attribution is required.** FMOD's license requires that products using it
  credit FMOD by Firelight Technologies in their documentation or credits.
* **Commercial use requires registration** with Firelight, and a paid license
  above their revenue threshold. Non-commercial and small-budget projects are
  covered by their free tier.

Read the current terms and register at <https://www.fmod.com/licensing> before
shipping anything built on this. The thresholds and conditions change, so treat
their page as the authority rather than this file.

### Steam Audio 4.8.1 — Valve Corporation

`lib/phonon.dll`. Licensed under the **Apache License, Version 2.0**. The full
text is in `licenses/steam-audio-Apache-2.0.txt`.

Apache 2.0 permits redistribution, including commercially, provided you keep
the license text with it and state any changes you made. This package ships
Steam Audio unmodified.

### sound_pool.nvgt — Blastbay Studios

`sound_pool.nvgt` is a derived work, not original code. It began as the sound
pool shipped with BGT and NVGT, Copyright (C) 2010-2014 Blastbay Studios, under
a zlib-like license, and was reworked for this engine.

That license asks three things, and the file's own header records that they are
met: the origin is not misrepresented, the file is marked as modified, and the
notice is kept. The modifications are released under the same terms, so the file
stays as free as it arrived. **The "all rights reserved" at the top of this
document does not apply to it.**

### Opus 1.3.1 — Xiph.Org Foundation and others

Compiled into `king_audio_engine.dll`. Licensed under the **BSD 3-Clause**
license. The full text, with its copyright holders, is in
`licenses/opus-BSD-3-Clause.txt`.

BSD 3-Clause permits redistribution in binary form provided the copyright
notice, the conditions and the disclaimer are reproduced in the documentation.
Reproducing `licenses/opus-BSD-3-Clause.txt` alongside your build satisfies
that.

---

## What you have to do when you ship a game with this

1. Keep `licenses/` next to your build, or reproduce both license texts
   somewhere in your documentation or credits.
2. Credit **FMOD by Firelight Technologies Pty Ltd** in your credits, and check
   your project against their licensing terms.
3. Credit **Steam Audio by Valve Corporation** and **Opus by the Xiph.Org
   Foundation**. A line each in your credits is enough.
4. If you ship `sound_pool.nvgt`, keep its header comment intact. That header is
   what satisfies Blastbay's license.

None of this is legal advice. If your project is commercial, read the four
licenses yourself.
