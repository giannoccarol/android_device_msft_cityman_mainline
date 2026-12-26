# Aurora Store

[Aurora Store](https://gitlab.com/AuroraOSS/AuroraStore) finds and installs the apps of Google Play
without a Google account. It is the work of **AuroraOSS** (Rahul Patel, `whyorean`, and contributors),
under the GPL-3.0-or-later license.

`AuroraStore.apk` is the file of their release page, not changed:

| | |
|---|---|
| Version | 4.8.6 (78), the normal variant |
| From | [release 4.8.6](https://gitlab.com/AuroraOSS/AuroraStore/-/releases/4.8.6), `AuroraStore-4.8.6.apk` |
| Source | [tag 4.8.6](https://gitlab.com/AuroraOSS/AuroraStore/-/tree/4.8.6), commit `425156ec0f96de17a07e97a3fee2735b54cff172` |
| SHA-256 | `2d8af441c4c6ba638bd549c281dc8bea04bd8ae8389c916bfb11a92fb7e75045` |
| Certificate, SHA-256 | `4c626157ad02bda3401a7263555f68a79663fc3e13a4d4369a12570941aa280f`, the one in the README of AuroraOSS |
| Size in the system | 10 MB |

It is installed as a normal app, in `/product/app`: it has no privileged permission, and Android asks
before it installs something new. It keeps its own signature, so it updates itself like any other copy.

To take a newer version: put the new APK here, check its certificate
(`apksigner verify --print-certs AuroraStore.apk`) and change the lines above. If the new APK asks for
other `uses-library` entries (`aapt2 dump badging`), they go in `Android.mk`, or the build stops.
