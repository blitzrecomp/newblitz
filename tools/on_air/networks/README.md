# Broadcasters' marks for On Air's Network Logos setting

`tools/on_air/redraw.py` puts these on the score bugs next to New Blitz's own mark; the app shows one or the other
(Settings → Graphics → Network Logos, **off** by default). NFL Network, TNF, MNF and SPORTS are set in our own font.

The files come from Wikimedia Commons (fetched 2026-12-24), where each is listed as public domain because it's too simple
for copyright. **They are still their owners' trademarks**, used here only to name the broadcast a style is modeled on.

| File | Commons file |
| --- | --- |
| cbs_eye | CBS Eyemark.svg |
| cbs_sports | CBS Sports (2021).svg |
| fox | Fox Broadcasting Company logo (2019).svg |
| nbc | NBC logo 2022 (vertical).svg, the peacock alone |
| espn | ESPN wordmark.svg |
| abc | ABC-2021-LOGO.svg |
| prime | Prime Video logo (2024).svg |
| netflix | Netflix 2016 N logo.svg |
| youtube | YouTube 2024.svg |
| tnt | TNT Logo 2016.svg |
| cw | The CW 2024.svg |

To take them all out of a build: empty `NETWORKS` in `redraw.py`, run `import.py`, rebuild. With no style carrying a
network's name the setting hides itself.
