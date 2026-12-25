APRS RX (IC-705 cleanroom CFW) - folder IC-705\APRS

This folder must exist on the card: APRS RX writes every packet it receives
to IC-705\APRS\LOG.TXT here (the module cannot make folders).
On the IC-9700 read IC-9700 for IC-705 in every folder name here.

LOG.TXT: one line a packet, CR LF at the end:
  YYYY-MM-DD HH:MM:SS SRC>DEST,PATH:information
  - the date and time are the radio's clock (local time)
  - "SRC>DEST,PATH:information" is the usual TNC2 text form; a * follows the
    last digipeater that has repeated the packet
  - CR and LF inside the information are written as <0x0d> and <0x0a>;
    every other byte is written as received
Delete or move LOG.TXT on a PC when it gets large; APRS RX makes a new one.

Settings: IC-705\APRS.SET, one "key=value" a line (freq, log, mycall, lat, lon,
map_kanji, tx_path, tx_symbol, tx_comment, tx_ambiguity, tx_delay, tx_level,
tx_space) and 

Your station licence (Japan): to write this firmware to a real radio and use an
application that can transmit, as this one can, your radio station needs the change
application (musenkyoku no henko shinsei) first. Each user files it for their own radio.

Transmitting: off at every start. APRS RX sends a position beacon only after
[TX] on the list, [TX: OFF] and YES on the APRS TX page, and then only by
[SEND NOW] (APRS PLUS: also by itself, [AUTO]), on the first frequency of "freq".
Nothing is sent while the radio would transmit on another frequency than it
receives on (split, duplex): the APRS TX page then shows "TX ON" and that one.
A press of the PTT sends no beacon (the radio's own voice transmission only).
While it is on, the voice memory T7 (IC-705\VoiceTx\voicetx7.wav) is 3 s of
silence; the recording that was there is kept in IC-705\AFSKT7.BAK and put
back when sending is turned off or APRS RX stops (IC-705\AFSKT7.INF marks it).
IC-9700: turn dualwatch (on when the radio is new) and the satellite mode off. With
two bands on the screen the list is not shown and nothing is sent; what is on the
air is stopped when one of them is turned on.

APRS frequencies in Japan (JAPAN'S BAND PLAN ONLY; elsewhere follow your country's):
  1200 bps AFSK: 144.660 MHz and 431.040 MHz (the "freq" setting: 144.660, or e.g.
  "144.660 431.040"). 9600 bps GMSK uses 144.640 MHz and 431.060 MHz; APRS RX does not
  decode 9600 bps.
