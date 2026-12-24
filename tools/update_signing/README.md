# Update signing

A launcher installs an update only when the release file's signature checks out (`launcher-qt/native/updater.cpp`,
`check_signature`). Every release file has one: an ECDSA P-256 signature over the file's SHA-256, DER-encoded, as
`openssl dgst -sha256 -sign` writes it. `tools/ci_release_files.sh` makes them in each package job of a tag's release and
checks each one against `public_primary.pem` before uploading; without the key, or with a wrong one, nothing is uploaded
and the release stays a draft. A release without signatures is never offered to a launcher.

**Where they are:** in the release's description, as its last line, a comment the release page does not show:
`<!-- [](ucmr-signatures <file>=<Base64> ...) -->`. While the release is a draft they are files, `<file>.sig`; the job
that publishes it moves them.

**Editing the notes of a published release: keep that line.** Without it launchers are no longer offered the release.
(`gh release edit --notes` replaces the whole description; read it first and add the line again.)

**The bridge:** the launcher of 0.86.087 looks for `.sig` files
only and skips releases without them. So the first release with hidden signatures also keeps the `.sig` files of the packages a launcher installs: 0.86.087 updates to it, and from
there to the newest one. Keep those files. The script makes another bridge by itself when none is left among the 100
releases a launcher looks through. `test_publish.sh` tests all this in the Linux build.

On x64 Windows every launcher up to 0.86.103 has the launcher core of 0.86.087, and the releases made before the
script stopped keeping it have that package's `.sig` file. Those from 0.86.105 on are the bridges there: keep
`UCMR_windows_x64.zip.sig` on them. They are newer than the other systems' bridge, so the script's next bridge
(which keeps every package's file) comes before they leave the 100 releases.

| File | What it is |
|---|---|
| `public_primary.pem` | the public half of the signing key. Its private half is `UCMR_UPDATE_KEY`, the secret of the repository's `release` environment (the PEM as one base64 line), which only tag builds can read |
| `public_backup.pem` | a second key, kept offline, that the launcher also accepts: if the signing key is lost or leaks, releases switch to it without breaking anyone's update |
| `test_key.pem`, `public_test.pem` | a test key, public on purpose: the launcher accepts it only while `UNCHARTED_UPDATE_API` (a local releases list for the update tests) is set |

The points the launcher accepts are in `launcher-qt/native/update_keys.h`; `core_smoke` (`signature_checks`) checks
them with a known signature of each official key on every build.

**Changing the signing key** (only when it is lost or has leaked): put the backup's private key into `UCMR_UPDATE_KEY`,
have `tools/ci_release_files.sh` check against `public_backup.pem`, then make a new backup pair, add its point to
`update_keys.h` and its PEM here, and release. Launchers that have the backup key take that release; the old key is
removed from `update_keys.h` one release later.
