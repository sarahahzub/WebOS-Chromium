# Flags for testing

Switches for finding the cause of a problem or trying something that is off by default. For everyday use the settings in
[TV Tools](README.md#tv-tools) are enough. Flags can change or go away with any version.

## How to set a flag

You need SSH access to the TV (Developer Mode or a rooted TV).

1. Open the browser once, so that its folder `/tmp/io.github.sarahahzub.chromium` is there.
2. Write the flags into `media.opts` in that folder, one per line. For example:
   `echo memprofile=full >> /tmp/io.github.sarahahzub.chromium/media.opts`
3. Close the browser and open it again.

To turn all flags off, delete the file and reopen the browser:
`rm /tmp/io.github.sarahahzub.chromium/media.opts`. A TV restart also clears them.

## All flags

| Flag | What it does |
|---|---|
| `gpu=off` | Use software drawing to check a startup or display problem. Hardware video stays available. |
| `gpuprobe` | Run the graphics driver checks and record the results in `media.log`. |
| `memprofile=full`, `=medium`, `=saver` | That memory profile, whatever TV Tools is set to. |
| `js=lite`, `js=full` | Saver's lighter pages on or off, whatever the profile. `js=lite` also turns the optimizing JavaScript compilers off. |
| `wasmfree=N` | Refuse a WebAssembly memory of more than 96 MB when it is larger than N % of the free memory (default 120). `wasmfree=0`: no check. |
| `newtab=classic` | Chrome's New Tab page in any profile. `ntpbar=on` also brings back its Google bar and footer. |
| `navtrim=on`, `navtrim=off` | The memory cleanup after leaving a large page on or off, whatever the profile. |
| `fresh=off`, `fresh=N` | `off`: one page process for all sites, as in 1.1.39 and older. `N`: a new process above N MB instead of 32; `fresh=0` always starts a new one. |
| `settle=off` | Don't free a page's loading garbage 5 seconds after it has loaded. |
| `strings=off` | Don't compress the large scripts and styles of the page on screen. |
| `fork=off` | Start the process that pages are copied from as a second full program. |
| `zygote=off` | Start every page process from scratch, as in 1.1.39 and older. |
| `vthrottle=on` | Offer 30 fps video decoded in software only every second screen refresh (drops about 5% of its frames). |
| `pictures=off` | Chromium's own limit for unused decoded pictures (192 MB) instead of 8 MB. |
| `tiles=off` | Keep drawn parts of a page that are far from the screen until the page has been still for 30 seconds. |
| `jxl=on` | Offer sites JPEG XL pictures. Off because decoding one can take seconds here, and such sites have AVIF or WebP too. |
| `readahead=off` | Don't read the browser's files ahead while the start is prepared. |
| `live=off` | webOS 5 and newer: live streams (cloud gaming, video calls) are decoded in software, as in 1.1.38 and older. |
| `guard=off` | Don't close a page when the TV is about to run out of memory. |
| `crashdumps=on` | Write crash files to `data/profile/Crash Reports`. They are never sent. |
| `stats=on` | Collect Chrome's internal statistics, for `chrome://histograms`. |
| `storage=separate` | The storage service in its own process, as in 1.1.28 and older. |
| `maintenance=classic` | TV Tools wakes every 30 seconds for its memory check, as in 1.1.28 and older. |
| `ndl-rate=on` | Try hardware playback speed on supported TVs. This changes load options even at 1×. Software speed control is the default. |
| `ndl-refill=off` | Skip the hardware pause and resume when a video runs out of buffered data. |
| `ndl-prime=off` | Resume as soon as the required tracks have data. Use this to compare recovery after buffering on TVs that support hardware pause. |
| `smp=ndl` | webOS 3.9 and 4: hardware video through LG's older NDL player instead of the buffered player. |
| `hwvideo=on` | webOS 3: use LG's player again after it failed once and was turned off. |
| `esaudio=off` | webOS 5 and newer: a video's AAC or Opus sound is decoded by the browser and sent to the TV as PCM, as in 1.1.7 and older, instead of going to the TV's own decoder. `esaudio=aac` does this for Opus only. |
| `esaudio=on` | webOS 4 (test): a video's AAC sound goes to the TV's own decoder instead of being decoded by the browser. Opus sound (most YouTube videos) stays as before. |
| `dolby=off` | webOS 5 and newer: sites aren't offered Dolby Digital (AC-3, E-AC-3) sound, as in 1.1.26 and older. |
| `hdr=off` | No HDR: pages see an SDR screen and the TV isn't told about HDR video, as in 1.1.26 and older. `hdr=on` turns HDR on without asking the TV whether it supports it. |
| `dovi=on`, `dovi=off` | Dolby Vision on or off, whatever TV Tools is set to and the TV reports. `dovi=on` needs HDR to be on. |
| `omnibox=lite` | A lighter address bar for the remote: 5 suggestions, fewer suggestion sources, and suggestions only after a short pause in typing. On an LG C1 it reacts in about 90 ms instead of 160 ms. |

## Reproducing two closely spaced gaps

From `source/tools/media`, generate a local test clip and serve that directory on a trusted LAN.

```sh
ffmpeg -f lavfi -i testsrc2=s=640x360:r=25 -f lavfi -i sine=sample_rate=48000 \
  -t 9 -c:v libx264 -profile:v main -level 3.1 -bf 0 -g 250 -sc_threshold 0 \
  -force_key_frames 4,6 -c:a aac -movflags +empty_moov+default_base_moof+frag_keyframe refill.mp4
python3 -m http.server 8000
```

Open `http://HOST:8000/refill.html` on the TV and select **Run**. The page deliberately runs
out of data twice, with two seconds of video between gaps. Check that the picture advances
smoothly after the second refill and after the backward seek. PASS covers the browser clock
and readiness events. Check the picture separately.

To try a short refill, regenerate the file with `4,4.32` instead of `4,6` and reload the page.
The browser may wait for more data or play the 320 ms fragment and stall again.
Playback must recover after the final fragment in either case.

Repeat with just `ndl-prime=off` to isolate the effect of filling the decoder before resuming,
then with just `ndl-refill=off` to compare against playback without hardware pause on starvation.
Restart the browser for each change. Keep the same clip and speed across runs.

## Checking independent audio and video gaps

From `source/tools/media`, generate the separate tracks and serve them as above.

```sh
ffmpeg -f lavfi -i testsrc2=s=640x360:r=25:d=8 -c:v libx264 -profile:v main -level 3.1 \
  -bf 0 -g 100 -sc_threshold 0 -movflags +empty_moov+default_base_moof+frag_keyframe video.mp4
ffmpeg -i video.mp4 -vf "select='lt(t,4)+gte(t,7)'" -fps_mode vfr -c:v libx264 -profile:v main \
  -level 3.1 -bf 0 -g 100 -sc_threshold 0 -movflags +empty_moov+default_base_moof+frag_keyframe long.mp4
ffmpeg -f lavfi -i sine=sample_rate=48000:duration=12 -c:a aac -movflags +empty_moov+default_base_moof audio.mp4
```

Select **Separate tracks** on the same page. This checks that the playback clock
uses buffered audio during a short video gap, stops when audio runs out during
a long frame and ignores late video frames that are already behind playback.

## Checking a seek with a full video input

On a Linux host with a C compiler, Wayland development headers and `wayland-scanner`,
run `sh source/tools/media/check-close.sh` from the checkout root. The test simulates
a decoder refusing video while the connection stays open. It checks that audio and
the close acknowledgement still get through and that the next stream receives no stale video.
