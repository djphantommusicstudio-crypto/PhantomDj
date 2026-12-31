# Local music discovery (offline)

Android: tap **Find music** in the existing library. The app requests only
READ_MEDIA_AUDIO on Android 13+ or READ_EXTERNAL_STORAGE with maxSdkVersion 32
on older supported devices, then queries shared MediaStore music metadata in
background batches. It does not crawl private folders, photos, video or network
services. Tracks are indexed by MediaStore content URI, and no audio copy is
made by scanning. Loading a discovered track makes a bounded temporary decoder
snapshot (512 MiB maximum); its lifetime follows the Media reference. Explicit
Import remains available and keeps its previous durable app-private copy.
MediaStore and supported SAF aliases are deduplicated when the provider can
resolve their identity. Unresolved unrelated/provider aliases are not guessed.
If permission is denied or revoked, manual file selection still works and
prior library metadata is retained. MediaStore can only see indexed shared
music, not private folders or media excluded by Android indexing.

Windows: choose **Scan folder**; the folder chooser starts at Music. Only
selected roots are recursively indexed, without following symlinks. **Rescan**
reuses those selected roots. Both platforms support cancelling scans and keep
completed batches; incomplete scans never infer missing files. The catalog
retains favorites, ratings, playlists, cues and manual grid data during rescans.
A changed file's automatic analysis is invalidated in the visible row and
recalculated when loaded. Discovery itself does not synthesize BPM or key.

## Validation
- Native integration tests generate synthetic tone WAV fixtures, scan a selected
  folder and nested folder, reject an unselected outside folder, rescan changed
  metadata while preserving user annotations, cancel and load different files
  directly into A/B, and retain a deleted file's catalog row as unavailable.
- A separate native test exercises MediaStore-URI batch merging without
  opening an Android provider and verifies interrupted permission scans preserve
  user data. This does not prove Android runtime permissions or loading.
- On a real Pixel: fresh install or revoke music access; Find music, deny,
  verify Import still works; grant, verify multiple local songs appear without
  importing each; search artist/title, load and hear both decks, rescan without
  duplicates, remove a test file and rescan, revoke permission and reopen app,
  confirm existing playlists/cues remain and unavailable tracks do not play.
  Include a Music/ subfolder, one file with WAV/MP3 metadata and removable
  storage when available. Verify cancellation during large-library indexing.
- On a real Windows PC: select Music or another explicit folder, search tracks,
  load both decks without file-by-file import, change/add/remove a fixture and
  rescan. Try disconnecting a selected external drive and reconnecting it.
- CI compilation/artifact checks are separate from the physical tests above.
