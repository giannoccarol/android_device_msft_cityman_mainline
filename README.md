# Update list for the LineageOS Updater (cityman_mainline)

`a17` is the list of builds in the API v2 format of the LineageOS Updater, written from the zip attached to
the latest release. Only the test builds made before the first release read it. The released builds read the
file `ota` of the latest release (`lineage.updater.uri` in `properties/product.prop` of the
`lineage-24-cityman` branch), which has the same content. The Updater offers a build that is newer than the
one running.

This branch holds only these two files.
