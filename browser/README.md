# Browser

The ROM comes with [Firefox](https://www.mozilla.org/firefox/android/) in place of Jelly, which is only a
window over the WebView of the system. It is the work of **Mozilla** and its contributors, under the
MPL-2.0 license. Firefox and its logo are trademarks of the Mozilla Foundation; this ROM is not theirs.

It is the file of their release page, not changed, with their signature: it updates itself from Aurora
Store or Google Play like any other copy.

| | |
|---|---|
| Version | 162.0.2, arm64 |
| From | [archive.mozilla.org](https://archive.mozilla.org/pub/fenix/releases/162.0.2/android/fenix-162.0.2-android-arm64-v8a/) |
| Source | [mozilla-firefox/firefox](https://github.com/mozilla-firefox/firefox), `mobile/android` |
| SHA-256 | in `browser.conf` |
| Certificate, SHA-256 | `a78b62a5165b4494b2fead9e76a280d22d937fee6251aece599446b2ea319b04`, the one of Google Play |

`fetch.sh` downloads and checks it: it is too big for GitHub. Run it before `installer/make-zip.py`.

## Where it is on the phone

With its libraries it takes 350 MB, and with the Google apps there is no room for it in the system. It has
a partition of its own instead: the `vendor` one of the 3.10 builds (260 MiB), which nobody uses any more.
`make-zip.py` puts it in a compressed image (EROFS, 218 MiB), the zip writes it there and Android mounts it
on `/oem`, where it looks for apps by itself. If the image is not there the phone starts all the same,
without a browser.

To take a newer version: change `browser.conf` (check the certificate with `apksigner verify
--print-certs`), run `fetch.sh`, update the lines above. The image must stay under 260 MiB, or `make-zip.py`
stops.
