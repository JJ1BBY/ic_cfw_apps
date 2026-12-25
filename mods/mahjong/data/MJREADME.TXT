MAHJONG module files, in the card's folder IC-705, IC-7300 or IC-9700 (the radio's name)
  MJTILES.BIN  tile pictures (design A) and half-width katakana, made by tools/mahjong/tiles.py
  MJSAVE.BIN   the game in progress;  MJHISC.BIN  the top 10;  MAHJONG.SET  the rules

Your station licence (Japan): to write this firmware to a real radio and use an
application that can transmit, as this one can, your radio station needs the change
application (musenkyoku no henko shinsei) first. Each user files it for their own radio.

After your own riichi the drawn tile is discarded by itself, also at a table over the air
(then the radio transmits by itself, until the hand ends). It stops and asks when you can
win or make a closed kan. Touch [AUTO: ON] to turn it off for the hand and discard by
yourself (touch again: on). The next riichi has it on again.

The table over the air (DV, FM, FT4) sends only while the radio would transmit on the
frequency it receives on: not in split, duplex or a satellite mode. The table's screen
then says "CANNOT SEND: TX IS NOT ON THE RX FREQUENCY (SPLIT, DUP)".
IC-9700: turn dualwatch (on in a new radio) and the satellite mode off first; with either
on it does not send. The game never changes these settings.

FM path (1200 bps AFSK) - frequencies: JAPAN'S BAND PLAN ONLY
  These are for Japan. In any other country follow that country's rules and band plan.
  Check the current band plan before you transmit. The module never sets the frequency:
  tune the radio yourself.
  FM 1200 bps AFSK is wider than 3 kHz: only in the segments for all emission types
  with no note in the band plan, not in narrow-band or no-data segments:
    28 MHz   29.00-29.30 MHz
    50 MHz   51.00-54.00 MHz (not 51.00 itself: the calling frequency)
    144 MHz  144.60-144.70 MHz (narrow; APRS uses 144.660 and 144.640)
    430 MHz  431.00-431.40 MHz (APRS uses 431.040 and 431.060)
    1200 MHz 1273-1290, 1293-1295.8, 1296.2-1299 MHz (1295.00 is the calling frequency)
  Between IC-705s, 431.00-431.40 MHz first (away from 431.040 and 431.060).
  Keep off 144.660 and 431.040: APRS runs there all the time.

The font license below is mods/mahjong/fonts/OFL-NotoSansJP.txt in the source.

The tile kanji and the half-width katakana in MJTILES.BIN (made by tools/mahjong/tiles.py) are
bitmaps rendered from the font Noto Sans JP, version 2.04 (the variable font NotoSansJP-VF.ttf).
The font's own copyright and license notice (its name table, IDs 0 and 13) read:

  (c) 2014-2021 Adobe (http://www.adobe.com/), with Reserved Font Name 'Source'.

  This Font Software is licensed under the SIL Open Font License, Version 1.1. This Font
  Software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
  either express or implied. See the SIL Open Font License for the specific language,
  permissions and limitations governing your use of this Font Software.

The bitmaps are a Modified Version in the sense of the license below and are distributed under
the same license. They do not use the Reserved Font Name. The font file itself is not distributed.

-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font creation
efforts of academic and linguistic communities, and to provide a free and
open framework in which fonts may be shared and improved in partnership
with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded,
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply
to any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software components as
distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to, deleting,
or substituting -- in part or in whole -- any of the components of the
Original Version, by changing formats or by porting the Font Software to a
new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed, modify,
redistribute, and sell modified and unmodified copies of the Font
Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the corresponding
Copyright Holder. This restriction only applies to the primary font name as
presented to the users.

4) The name(s) of the Copyright Holder(s) and the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created
using the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
