# Camera pipeline (Nexus 5, Linux 7.3)

Borrowed in-process camd (`components/camera/`, always `CAMD_V4L2=1` on
7.3; the 3.4 transport branches are compiled out) publishes centred
1080x1080 luma frames to the `/tmp/goldfish/frame` seqlock at ~13 fps.
Everything downstream mirrors kern-nexus's scanner split:

```
sensor -> camd (V4L2 binned 1640x1232, native 1080x1080 centre luma)
       -> platform_goldfish.cpp: shm copy, AE (p95 target 180)
       -> UI tick: present native frame + queue copy
       -> decode worker thread: quirc on the native 1080x1080 frame
       -> payload ring -> UI handlers (seed / wallet / confirm)
```

## Preview presentation

The scan screens' logical preview rect (0,48, 240x180) maps to the
full-width physical rect (1080x810) at 4.5x.  Instead of downscaling
into the LVGL image and scaling back up in the flush (which turned
sensor noise into 4.5x blocks and capped the rate), the BSP flush
blits the raw square frame directly into fb0 — rotated 90 deg CW,
cropped to the upright 4:3 band (centre half when zoomed, optional
180 deg flip) — and skips the registered LVGL overlay rects (corner
brackets, zoom chip) that were already scaled there, so overlays stay
solid.  This is the goldfish equivalent of kern's
`bsp_display_blit_l8_rot90cw` native preview.  Non-square frames fall
back to the LVGL preview image.  `preview_buf` is only a cheap
point-sampled copy for steady detection; written-page matching uses
the still copied from `platform_camera_still()`.

## Decode

A background worker thread (started per scan session, joined on page
exit / page-read) owns the quirc instance and decodes each queued
native frame; the UI polls a 4-deep payload ring every tick and runs
the existing seed/wallet/confirm handlers.  Measured on a dense paper
v17 descriptor: ~12 decode attempts/s at ~55 ms average while the
preview keeps presenting at the camd publish rate, independent of
decode.  A synchronous fallback decode runs if the worker cannot
start.  Finder counts from the worker drive the Scan-seed
shutter-arming logic.

## AE/AF and written words

Auto-exposure is ported from kern's `app_video_camera.c` (p95 level,
target 180; short cap `0x0600`, Scan-seed long cap `0x09c8` for held
still pictures, luma/gain ordering and settle/lock hysteresis).
Tapping the preview requests a camd autofocus sweep ('R') and restarts
AE; the zoom chip toggles the centre-half preview crop (decode still
sees the full square).  Entering a scan page also requests a full
refocus, because a reused camd keeps the previous page's focus (a QR
page can leave the lens focused far when the user then holds a page
close).  While camd reports `sweeping`, AE is held still so exposure
changes don't abort the focus sweep; the shutter shows "Focusing" and
waits for the sweep before the hold-still countdown.

Scan seed's steady detector compares 4x4 block averages of the preview
with each frame's mean removed, and uses the percentage of strongly changed
blocks (rather than a raw block count) so sensor grain and AE brightness steps
don't look like hand movement and the shutter ring can fill; the Nexus target
also builds `preview_buf` from a 4x4 area average of the native frame instead
of point sampling, avoiding aliased grain. During a focus sweep the steady
ring stays empty, but the tap's overall timeout is not reset, so a stuck sweep
can't leave "Hold still"/"Focusing" up forever.  A shutter tap before the
camera's first frame is kept armed and starts its countdown from that first
frame, instead of timing out into "No picture yet" and making the next tap
disarm.

Written-word reading has two platform paths:

- **Board/simulator (RAM-limited):** `platform_camera_still()` (240x180) plus
  `platform_camera_band()` strips at 2x (480x360, CAM_ZOOM=2).  The 700ms
  hold-still gate remains, and bands cut from later frames are matched back to
  the still by `page_band_shift()`.  In dim light
  `platform_camera_still_average()` accumulates 2-8 frames into the still and
  strips come from that averaged still.
- **Nexus target:** the tap needs only a 150ms settle (movement no longer
  cancels it).  `platform_camera_page_frame()` captures one or two consecutive
  native frames within 250ms (falling back to the current preview frame) and keeps the
  sharpest rendered as the upright 4:3 preview-band frame (normally
  1080x810).  Word finding runs on a 540x405 half-size copy, and every word
  strip is cut from that same frozen frame at zoom 2.  There are no later band
  frames, no `page_band_shift()` motion window, and no multi-frame "Hold still
  until done" wait; boxes and strips cannot drift apart from hand movement.
  Words found's 240x180 photo is a box-average of the captured frame (not
  point-sampled, which amplifies grain); no extra blur is applied there because
  a 3x3 pass washes out 10-pixel-tall words.  Boxes are trimmed to their inked word columns in the
  page reader so a lifted paper corner/shadow cannot make an outline too wide
  and squeeze the word strip; on the target, wide very short shadow/edge
  strokes are dropped as non-words and strip padding outside the word's own
  row is cleared so adjoining rows do not bleed into its strip.  QR decoding still runs in the
  background and handles real QR payloads, but finder-only detections (quirc
  false positives on dense handwriting) no longer disarm the page shutter.
  Borderline word reads get a second pass on a 1.2x widened ink region; it is
  accepted only when that pass independently picks the same word above the
  normal margin (recovers short written prefixes such as `DIVI` -> `divide`
  without lowering `WR_MIN_MARGIN`).  The capture status reads
  "Taking picture / One moment".

## MicroSeed disk reading (not implemented)

The current written-word pipeline assumes a flat page: `page_reader.cpp`
finds rows of words and cuts rectangular strips, and `word_reader.cpp`
recognises printed/written word strips (including 4-letter prefixes). A
stamped circular disk needs a separate reader: circle/ring detection (outer
and inner concentric rows), orientation/start detection (numbering in
standard layout, or rotation/sequence scoring for compact since it has no
marker symbol), polar unwrap into 60-character row images, character/word
segmentation, and recognition of stamped glyphs — potentially retraining the
word model on real stamped samples. This is deferred R&D, not part of the
current release; real compact and standard disk samples with known ground
truth are needed before choosing between classical segmentation and a
retrained model.

## Power

- Duplicate camd `frame_seq` frames are skipped (no re-copy/re-decode).
- The 60 s screensaver idle timer closes camera pages immediately
  (Scan seed / Scan QR / backup scan / page reading) and engages the
  screensaver on Home/Wallet; a short power press on a camera page
  does the same.  The 300 s session timeout remains the wipe/power-off
  backstop everywhere.
- After the last client disconnects, camd quiesces
  (`idle_stop_after=15 s` + 1 s grace), unlinks its sockets and exits;
  the sensor stream stops and no camd child remains.
- `CAMD_TARGET_FPS` pacing is not used: the fixed 200 ms frame-age
  drop threshold interacts badly with the V4L2 ring (tried, reverted).

Serial `/dev/fb0` grabs tear while the preview is being written at
rate; that is a grab artifact.  Live panel presentation was verified
on device by the user.
