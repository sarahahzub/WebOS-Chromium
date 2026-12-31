// cnrun: the app's bin/run (appinfo "main"). Starts Chrome (bin/run.sh) as a child and stays its parent as the
// hardware video service.
//
// Why a C program: luna-service2 grants the app's bus names (com.webos.media.client.* ...) only to the executable
// named in the app's role, which is bin/run. A shell script there shows up as /bin/sh, and Chrome's exe is
// browser/chrome, so neither may talk to LG's media server. This process can, so it drives LG's NDL DirectMedia
// (hardware decode of H.264/HEVC/VP9/AV1, picture on the TV's video plane under Chrome's window).
//
// Protocol on the Unix stream socket $CN_MEDIA_SOCK (one message = cn_hdr + payload, host byte order):
//   OPEN  (renderer)  cn_open [+ epoch [+ flags]]             -> unload old stream, load new one
//   VIDEO (renderer)  int64 pts_ms + one access unit          -> NDL_DirectVideoPlay
//   AUDIO (renderer)  int64 pts_ms + S16LE stereo PCM, or one AAC/Opus frame after AUDIOCFG -> NDL_DirectAudioPlay
//   AUDIOCFG, VOLUME (renderer) compressed audio, see cn_audiocfg below
//   HDR   (renderer) PQ/HLG video's colour and mastering display, see cn_hdrcfg below (patch 0077)
//   DOVI  (renderer) Dolby Vision profile of the stream that follows, see cn_dovicfg below (patch 0087)
//   CLOSE (renderer)  token [+ uint32 requesting ordered CLOSE acknowledgement] -> unload if current
//   GEOM  (viz)       token + video rect in window pixels      -> place the video plane (own exported window)
//   WINID (browser)   window id Chrome exported from its own window surface -> used for SetWindowId; LSM shows
//                     a video window only when it belongs to the app window (ours alone stayed black)
//   VSIZE (to browser) uint32 w,h of the stream on every OPEN, so the browser sets the plane's source region
//   LIVE  (renderer)  token, before the OPEN of live video (patch 0108), see "live video" below. Answer: LIVE when
//                     LG's player has loaded (frames may come now), or LOST
//   LOST  (to renderer) zero length: the decoder isn't free, or another video has taken it (live video: patch 0108, it
//   goes
//                     on in software; ordinary video: patch 0099, it restarts when the page resumes it)
//   KEY   (to renderer) zero length: LG's player refused a frame of live video, a key frame is needed
//   NOHW  (to renderer) zero length: an NDL call failed, hardware video is off for this session (webOS 3 and 4)
//   PLAY  (renderer)  before the OPEN of a stream that starts paused, and when it plays on (patch 0099)
//   STATE, ASK (renderer) does this video play, has it been played; ASK wants the decoder for a paused one (patch 0099)
//   ASK, BUSY, FREE (to renderer) zero length: granted, refused, the other video has stopped (patch 0099)
// pts_ms is the renderer's presentation time in ms since its OPEN. The renderer paces sending (small lead).
// webOS 4 has NDL API 1 (no Load, no SetWindowId, no pts): ndl_open_old() and stream_open_old() below.
// On webOS 3 and 4 the launcher drives LG's buffered player itself ("direct player", sf_*), with NDL API 1 as the
// fallback.
//
// NDL order that works on webOS 10: SetWindowId(exported window) BEFORE Init(appId), then
// Load with video + audio info. Types from webosbrew/webos-userland (Unlicense); LG's library is dlopen()ed.
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <dlfcn.h>
#include <dirent.h>
#include <elf.h>
#include <gnu/libc-version.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <stdbool.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/personality.h>
#include <sys/socket.h>
#include <sys/utsname.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "webos-foreign-client-protocol.h"

enum {
  CN_OPEN = 1,
  CN_VIDEO = 2,
  CN_AUDIO = 3,
  CN_CLOSE = 4,
  CN_GEOM = 5,
  CN_SRC = 6,
  CN_WINID = 7,
  CN_VSIZE = 8,
  CN_NOHW = 9,
  CN_AUDIOCFG = 10,
  CN_VOLUME = 11,
  CN_HDR = 12,
  CN_DOVI = 13,
  CN_PLAY = 14,
  CN_LIVE = 15,
  CN_LOST = 16,
  CN_KEY = 17,
  CN_STATE = 18,
  CN_ASK = 19,
  CN_BUSY = 20,
  CN_FREE = 21,
  CN_PLAY_RATE = 32,
  CN_RATE_RESULT = 33,
  CN_RECOVER = 34,  // cn_rate: pause for refill (0), resume (1)
  CN_FEED_STALL = 35,  // bounded restart when the decoder stops accepting packets
  CN_VIDEO_FED = 36, CN_AUDIO_FED, CN_VIDEO_FULL, CN_AUDIO_FULL,
  CN_HOLD_PENDING = 40  // LG holds this stream until Play.
};
struct cn_hdr {
  uint32_t type, len;
};
struct cn_open {
  uint64_t token[2];
  int32_t codec, width, height, audio_rate, audio_channels, start_ms;
};
// Compressed audio (patch 0073), only offered when $CN_MEDIA_ES_AUDIO is set (es_setup):
//   AUDIOCFG (renderer, before its OPEN) cn_audiocfg + codec header: codec 1 AAC (each AUDIO block one frame with
//            its ADTS header), 2 Opus (one packet; header = OpusHead), 3 AC-3 and 4 E-AC-3 (patch 0073: one or more
//            sync frames as the demuxer gave them; no header needed). LG's buffered player decodes it.
//   VOLUME   (renderer) token + float 0..1, the page's volume: PCM was scaled in the renderer, compressed audio can't
//            be, so LG's player gets it (StarfishMediaAPIs::setVolume).
struct cn_audiocfg {
  uint64_t token[2];
  int32_t codec, rate, channels, object_type;
  uint32_t header_len;
};
// HDR (patch 0077), only when $CN_MEDIA_HDR is set (hdr_setup):
//   HDR (renderer, before its OPEN, or later when the colour changes) cn_hdrcfg: PQ or HLG video's colour code points
//       (ISO/IEC 23001-8, as in a VUI), and the mastering display and light levels when the stream has them.
struct cn_hdrcfg {
  uint64_t token[2];
  int32_t transfer, primaries, matrix, full_range, has_mdcv, has_clli;
  float rx, ry, gx, gy, bx, by, wx, wy, max_lum, min_lum, max_cll, max_fall;
};
// Dolby Vision (patch 0087), only when run.sh set CN_TV_DOVI=1 (the TV supports it and TV Tools' switch is on):
//   DOVI (renderer, before its OPEN) the stream's profile: 5 or 8, one HEVC layer with the Dolby Vision metadata in it.
struct cn_dovicfg {
  uint64_t token[2];
  int32_t profile;
};
struct cn_geom {
  uint64_t token[2];
  int32_t x, y, w, h;
};

typedef struct {
  struct {
    int width, height, type, unknown1;
  } video;
  union {
    int type;
    struct {
      int type, unknown1;
      const char *format, *layout, *channelMode;
      int sampleRate;
    } pcm;
    char padding[32];
  } audio;
} NDL_DATA_INFO;  // NDL_DIRECTMEDIA_DATA_INFO_T, API v2 (webOS 5+)

// NDL DirectMedia API 1 (webOS 4): types from webosbrew/webos-userland (Unlicense), include/libndl-media/
// NDL_directmedia_types.h and NDL_directmedia_v1.h. Field order and enum
// values as in those headers. Enum fields are plain ints (the same size on this ABI).
typedef struct {
  int width, height, source;
} NDL_DIRECTVIDEO_DATA_INFO_T;  // source: 1 = H.264 (the only one)
typedef struct {
  unsigned int number_of_channel, bit_per_sample;
  int no_delay_mode, no_delay_upper_time, no_delay_lower_time, channel, source, frequency;
} NDL_DIRECTAUDIO_DATA_INFO_T;  // no_delay_mode 1 = custom, channel 0 = main, source 1 = PCM, frequency: api1_rate()

static FILE *lg;
static FILE *hv_log;           // hardware video trial on webOS 3: the first lines also go to data/hwvideo.log, which is
static volatile int hv_lines;  // still there when the TV had to be switched off (media.log is in /tmp)
static void L(const char *f, ...) {
  if (!lg) return;
  flockfile(lg);  // whole lines, whichever thread writes
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  fprintf(lg, "%5ld.%03ld ", (long)t.tv_sec % 100000, t.tv_nsec / 1000000);
  va_list a;
  va_start(a, f);
  vfprintf(lg, f, a);
  va_end(a);
  fputc('\n', lg);
  fflush(lg);
  if (hv_log && hv_lines > 0) {
    hv_lines--;
    fprintf(hv_log, "%5ld.%03ld ", (long)t.tv_sec % 100000, t.tv_nsec / 1000000);
    va_start(a, f);
    vfprintf(hv_log, f, a);
    va_end(a);
    fputc('\n', hv_log);
    fflush(hv_log);
    fdatasync(fileno(hv_log));
  }
  funlockfile(lg);
}

// ---- where the launcher is in LG's libraries ----
// CRUMB("name") before a call into LG's NDL, CRUMB(NULL) after it. A fatal signal writes the crumb to media.log,
// and a watchdog thread logs a call that has taken more than 5 s, so a crash or hang inside NDL shows which call.
static const char *volatile crumb;
static volatile long crumb_since;  // CLOCK_MONOTONIC seconds when the crumb was set
static long mono_s(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec;
}
#define CRUMB(s)            \
  do {                      \
    crumb_since = mono_s(); \
    crumb = (s);            \
  } while (0)
static void crumb_fatal(int sig) {
  char m[160];
  const char *c = crumb;
  int n = snprintf(m, sizeof m, "fatal signal %d in %s\n", sig, c ? c : "the launcher's own code");
  if (lg && n > 0) {
    ssize_t w = write(fileno(lg), m, (size_t)n);
    (void)w;
  }
  signal(sig, SIG_DFL);
  raise(sig);
}
static void *crumb_watch(void *arg) {
  const char *seen = NULL;
  long seen_since = 0;
  int told = 0;
  for (;;) {
    sleep(1);
    const char *c = crumb;
    long since = crumb_since;
    if (c != seen || since != seen_since) {
      seen = c;
      seen_since = since;
      told = 0;
      continue;
    }
    if (c && !told && mono_s() - since >= 5) {
      told = 1;
      L("still in %s after %ld s", c, mono_s() - since);
    }
  }
  return arg;
}
static void crumb_setup(void) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = crumb_fatal;
  sa.sa_flags = SA_RESETHAND;
  int sigs[] = {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE};
  for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
  pthread_t t;
  if (!pthread_create(&t, NULL, crumb_watch, NULL)) pthread_detach(t);
}

// ---- NDL (dlopen) ----
static int (*ndl_init)(const char *), (*ndl_setwin)(const char *), (*ndl_unload)(void), (*ndl_quit)(void);
static int (*ndl_load)(NDL_DATA_INFO *, void (*)(int, long long, const char *));
static int (*ndl_vplay)(void *, unsigned, long long), (*ndl_aplay)(void *, unsigned, long long);
static const char *(*ndl_err)(void);
static int (*ndl_vbuflen)(int *), (*ndl_appstate)(int), (*ndl_setarea)(int, int, int, int);
// NDL API 1 entry points, filled by ndl_open_old(). Signatures: NDL_directmedia_v1.h and NDL_directmedia_common.h
// (webosbrew/webos-userland). NDL_DirectMediaInit takes (app_id, release callback) in API 1.
static int (*ndl1_init)(const char *, void *), (*ndl1_vopen)(NDL_DIRECTVIDEO_DATA_INFO_T *), (*ndl1_vclose)(void);
static int (*ndl1_vcb)(void (*)(unsigned long long)), (*ndl1_vplay)(const void *, unsigned int, unsigned long long);
static int (*ndl1_aopen)(NDL_DIRECTAUDIO_DATA_INFO_T *), (*ndl1_aclose)(void), (*ndl1_aplay)(void *, unsigned int);
static int ndl_mode;              // 0 none, 1 NDL API 1 ("old", webOS 4), 2 NDL API 2 ("new", webOS 5+)
static int old_vopen, old_aopen;  // which API 1 streams are open
static char hw_state[700];        // $tdir/hw.state: "bad" after an API 1 call failed
static int old_hw_off;            // 1: API 1 failed in this session; every later OPEN gets NOHW
static long vframes;
static int ndl_ok, inited, loaded, feed_silence;
static uint64_t cur_token[2];
static int cur_owner = -1;           // client fd that opened the current stream
static int cur_playing, cur_played;  // the current stream plays now / has been played (STATE, patch 0099)

// API 1 (webOS 4): every symbol is needed. A missing one turns hardware video off. Each name is looked up with dlsym
// directly, not with S(), so a miss only stops this path: if a TV lacks one, this returns 0 and the old path stays off.
static int ndl_open_old(void *h) {
#define O(v, n)                                            \
  do {                                                     \
    *(void **)&v = dlsym(h, n);                            \
    if (!v) {                                              \
      L("old NDL API: missing %s, hardware video off", n); \
      return 0;                                            \
    }                                                      \
  } while (0)
  O(ndl1_init, "NDL_DirectMediaInit");
  O(ndl_quit, "NDL_DirectMediaQuit");
  O(ndl_err, "NDL_DirectMediaGetError");
  O(ndl1_vopen, "NDL_DirectVideoOpen");
  O(ndl1_vclose, "NDL_DirectVideoClose");
  O(ndl1_vcb, "NDL_DirectVideoSetCallback");
  O(ndl1_vplay, "NDL_DirectVideoPlayWithCallback");
  O(ndl_setarea, "NDL_DirectVideoSetArea");
  O(ndl1_aopen, "NDL_DirectAudioOpen");
  O(ndl1_aclose, "NDL_DirectAudioClose");
  O(ndl1_aplay, "NDL_DirectAudioPlay");
#undef O
  *(void **)&ndl_appstate = dlsym(h, "NDL_DirectMediaSetAppState");
  return 1;
}
// Returns the NDL API the library has (ndl_mode): 2 for API 2 (NDL_DirectMediaLoad present), 1 for API 1, 0 for none.
static int ndl_open_lib(void) {
  void *h = dlopen("libNDL_directmedia.so.1", RTLD_NOW | RTLD_GLOBAL);
  if (!h) {
    L("dlopen: %s", dlerror());
    return 0;
  }
  if (!dlsym(h, "NDL_DirectMediaLoad")) {
    L("NDL_DirectMediaLoad absent: trying NDL API 1");
    return ndl_open_old(h) ? 1 : 0;
  }
#define S(v, n)                 \
  do {                          \
    *(void **)&v = dlsym(h, n); \
    if (!v) {                   \
      L("missing %s", n);       \
      return 0;                 \
    }                           \
  } while (0)
  S(ndl_init, "NDL_DirectMediaInit");
  S(ndl_setwin, "NDL_DirectMediaSetWindowId");
  S(ndl_load, "NDL_DirectMediaLoad");
  S(ndl_unload, "NDL_DirectMediaUnload");
  S(ndl_quit, "NDL_DirectMediaQuit");
  S(ndl_vplay, "NDL_DirectVideoPlay");
  S(ndl_aplay, "NDL_DirectAudioPlay");
  S(ndl_err, "NDL_DirectMediaGetError");
#undef S
  *(void **)&ndl_vbuflen = dlsym(h, "NDL_DirectVideoGetRenderBufferLength");
  *(void **)&ndl_appstate = dlsym(h, "NDL_DirectMediaSetAppState");
  *(void **)&ndl_setarea = dlsym(h, "NDL_DirectVideoSetArea");
  return 2;
}
static void hold_shown(void);
static void vol_event(int type);
static void load_event(int type);
static void load_cb(int type, long long num, const char *str) {
  L("ndl callback type=%d num=%lld str=%s", type, num, str ? str : "-");
  vol_event(type);
  load_event(type);
  if (type == 0) hold_shown();
}

// ---- live video (patch 0108, issue #57) ----
// WebRTC streams (cloud games, calls) arrive frame by frame, to be shown at once. They play on NDL's own game-streaming
// player, not on BUFFERSTREAM, which buffers for smooth films: no B-frames here, so its bursts (see smp_buffer) don't
// happen. Video only: the sound comes from the browser, in step with the picture by WebRTC's own timing.
// The TV has one decoder. LIVE asks for it: a video that got a frame in the last 2 s keeps it (the live stream is then
// decoded in software), a paused or finished one gives it up. A page's ordinary video that starts later takes it
// (LOST).
static int smp_has_feed(void);
static struct {
  uint64_t token[2];
  int set, busy;
} live_cfg;                          // the last LIVE, granted (set) or refused (busy)
static int live;                     // the current stream is live video
static long long live_t0, live_pts;  // the first frame's time, the last frame's place on LG's timeline (ms)
static long long vfeed_ms;           // when the current stream got its last video frame
static long long mono_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}
static void send_msg(int fd, const void *m, size_t n) {
  uint32_t type;
  memcpy(&type, m, sizeof type);
  ssize_t sent;
  do {
    sent = send(fd, m, n, MSG_NOSIGNAL | MSG_DONTWAIT);
  } while (sent < 0 && errno == EINTR);
  if (sent != (ssize_t)n) {
    L("message %u: %s", type, strerror(errno));
    // Partial messages break framing. Never silently lose a close acknowledgement.
    if (sent >= 0 || type == CN_CLOSE || type == CN_RATE_RESULT ||
        (type >= CN_FEED_STALL && type <= CN_HOLD_PENDING))
      shutdown(fd, SHUT_RDWR);
  }
}
static void tell(int fd, uint32_t type) {
  struct cn_hdr h = {type, 0};
  send_msg(fd, &h, sizeof h);
}
// patch 0099: the videos that lost the decoder. FREE tells them that the one that took it has stopped, BUSY that it
// plays again; one that still plays then takes the decoder again.
#define MAXC 96  // connections: one per video, and Chromium allows a page 75 players
static int lost_fds[MAXC];
static int n_lost;
static int closed_fd = -1;  // closed its stream and has not opened one since
static void lost_remove(int fd) {
  for (int i = 0; i < n_lost; i++)
    if (lost_fds[i] == fd) {
      lost_fds[i] = lost_fds[--n_lost];
      return;
    }
}
static void lost_add(int fd) {
  lost_remove(fd);
  if (n_lost < MAXC) lost_fds[n_lost++] = fd;
}
static void lost_tell(uint32_t type) {
  for (int i = 0; i < n_lost; i++) tell(lost_fds[i], type);
}
static void live_message(int fd, const unsigned char *p, uint32_t len) {
  if (len < sizeof live_cfg.token) return;
  live_cfg.busy =
      !ndl_ok || ndl_mode != 2 || (loaded && memcmp(cur_token, p, sizeof cur_token) && mono_ms() - vfeed_ms < 2000);
  live_cfg.set = !live_cfg.busy;
  memcpy(live_cfg.token, p, sizeof live_cfg.token);
  L("live video: %s", live_cfg.set ? "gets the decoder" : "decoder busy, software");
  if (live_cfg.busy) tell(fd, CN_LOST);
}
// ASK (patch 0099): a paused video wants the decoder. It stays with a video that plays, and with one that was watched
// and is paused now, unless the asking one was watched too (the user jumps in it).
static void ask_message(int fd, const unsigned char *p, uint32_t len) {
  struct {
    uint64_t token[2];
    int32_t playing, played;
  } a;
  if (len < sizeof a) return;
  memcpy(&a, p, sizeof a);
  int busy = loaded && memcmp(cur_token, a.token, sizeof cur_token) &&
             (live ? mono_ms() - vfeed_ms < 2000 : cur_playing || (cur_played && !a.played));
  if (busy) L("paused video: no decoder, another one %s", live || cur_playing ? "plays" : "was watched");
  tell(fd, busy ? CN_BUSY : CN_ASK);
}
static void feed_resume(void);
static void hold_on_state(int playing);
static void state_message(int fd, const unsigned char *p, uint32_t len) {
  struct {
    uint64_t token[2];
    int32_t playing, played;
  } a;
  if (len < sizeof a) return;
  memcpy(&a, p, sizeof a);
  if (loaded && fd == cur_owner && !memcmp(cur_token, a.token, sizeof cur_token)) {
    if (cur_playing != a.playing) {
      hold_on_state(a.playing);
      if (a.playing) feed_resume();
      lost_tell(a.playing ? CN_BUSY : CN_FREE);
    }
    cur_playing = a.playing;
    cur_played = a.played;
  }
}

// ---- LG's Starfish player ----
// NDL API 2 is a wrapper around LG's Starfish media pipeline: NDL_DirectMediaLoad builds a JSON message and passes
// it to StarfishMediaAPIs::Load (libplayerAPIs), and NDL_DirectVideoPlay / AudioPlay call StarfishMediaAPIs::Feed.
// NDL always loads Starfish's game-streaming player ("DIRECTMEDIA-ES-PLAYER", lowDelayMode and isGameMode true).
// cnrun exports both functions under their mangled names (-rdynamic in build.sh), so the dynamic linker binds NDL's
// calls to cn_smp_load / cn_smp_feed below, which replace the load message and fix up the feeds.
typedef _Bool (*smp_load_fn)(void *, const char *, void (*)(int, long long, const char *));
__attribute__((visibility("default"))) _Bool
cn_smp_load(void *self,
            const char *payload,
            void (*cb)(int, long long, const char *)) __asm__("_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_E");
// LG's normal buffered player ("BUFFERSTREAM", the one LG's own web runtime uses) replaces NDL's game-streaming
// "DIRECTMEDIA-ES-PLAYER", which shows H.264/HEVC with B-frames in bursts. The message is rebuilt from NDL's (codec,
// size, PCM rate, window id) with the JSON keys SS4S sends (mariotaku/ss4s modules/webos/smp/src/smp_player.c,
// LGPL-3.0, keys only). BUFFERSTREAM takes nanoseconds, NDL feeds milliseconds: cn_smp_feed scales them. media.opts
// "smp=game" keeps NDL's player. webOS 4 (NDL API 1) never gets here.
static int smp_buffer, smp_feeds_logged;
static long long smp_pts_scale = 1;
// Where the stream starts (cn_open.start_ms, patch 0099): after a seek the frames from the key frame up to it are only
// there for the decoder. LG's player gets it as ptsToDecode and doesn't show them. NDL's own player has no such field:
// its streams start at 0 as before (start_sub). media.opts "startpts=off" does that everywhere, "startpts=plain" keeps
// the times but not ptsToDecode.
static long long start_ms, start_sub;
static int start_mode = 1;  // 0 off, 1 on, 2 plain
static long long start_ns(void) { return start_mode == 1 ? start_ms * 1000000 : 0; }
struct cn_rate {
  uint64_t token[2];
  uint32_t epoch, id, desired, applied;
};
_Static_assert(sizeof(struct cn_rate) == 32, "media rate message");
_Static_assert(sizeof(struct cn_open) == 40, "media open message");

// Only the socket thread mutates this state. A seek creates a new OPEN epoch.
static struct {
  uint32_t epoch, applied;
  struct cn_rate pending;
  int attempts, refill_paused, hardware_rate;
  unsigned prime_reports;
  long long next, deadline;
} playback_rate;

static int rate_enabled, refill_enabled;
static _Bool (*smp_setrate)(void *, const char *), (*smp_ready)(void *);
static void *smp_self;  // NDL's player object while the current stream runs on BUFFERSTREAM (for setVolume)

// ---- LG's player library (libplayerAPIs) ----
// At startup only its table of names is read: loading it brings in about 60 other libraries, 0.2-0.4 s on a TV, and the
// browser had to wait for that. player_load() loads it once the browser has been started.
static struct {
  const unsigned char *m;
  size_t n;
  const Elf32_Phdr *ph;
  int phn;
} pf;
static const void *pf_at(uint32_t va, uint32_t len) {  // an address in the library -> its place in the file
  for (int i = 0; i < pf.phn; i++) {
    const Elf32_Phdr *p = &pf.ph[i];
    if (p->p_type != PT_LOAD || va < p->p_vaddr) continue;
    uint64_t off = (uint64_t)va - p->p_vaddr;
    if (off + len <= p->p_filesz && off + p->p_offset + len <= pf.n) return pf.m + p->p_offset + off;
  }
  return NULL;
}
static int pf_word(uint32_t va, uint32_t *v) {
  const void *p = pf_at(va, 4);
  if (p) memcpy(v, p, 4);
  return p != NULL;
}
static int pf_same(uint32_t symtab,
                   uint32_t strtab,
                   uint32_t strsz,
                   uint32_t i,
                   const char *name) {  // symbol i is `name`
  const uint32_t len = strlen(name) + 1;
  const void *p = pf_at(symtab + i * sizeof(Elf32_Sym), sizeof(Elf32_Sym));
  Elf32_Sym y;
  if (!p) return 0;
  memcpy(&y, p, sizeof y);
  if (y.st_shndx == SHN_UNDEF || y.st_name >= strsz || strsz - y.st_name < len) return 0;
  p = pf_at(strtab + y.st_name, len);
  return p && !memcmp(p, name, len);
}
static int pf_defines(const char *name) {  // 1 = the library defines it, 0 = it doesn't, -1 = can't tell
  uint32_t sym = 0, str = 0, strsz = 0, gnu = 0, sysv = 0;
  for (int i = 0; i < pf.phn; i++) {
    if (pf.ph[i].p_type != PT_DYNAMIC || pf.ph[i].p_offset > pf.n) continue;
    const size_t n = (pf.n - pf.ph[i].p_offset < pf.ph[i].p_filesz ? pf.n - pf.ph[i].p_offset : pf.ph[i].p_filesz) / 8;
    for (size_t k = 0; k < n; k++) {
      Elf32_Dyn d;
      memcpy(&d, pf.m + pf.ph[i].p_offset + k * 8, sizeof d);
      if (d.d_tag == DT_NULL) break;
      if (d.d_tag == DT_SYMTAB) sym = d.d_un.d_ptr;
      if (d.d_tag == DT_STRTAB) str = d.d_un.d_ptr;
      if (d.d_tag == DT_STRSZ) strsz = d.d_un.d_val;
      if (d.d_tag == DT_HASH) sysv = d.d_un.d_ptr;
      if (d.d_tag == DT_GNU_HASH) gnu = d.d_un.d_ptr;
    }
  }
  if (!sym || !str || !strsz || (!gnu && !sysv)) return -1;
  uint32_t h = 0, nb, i;
  if (sysv) {
    uint32_t nc;
    for (const unsigned char *c = (const unsigned char *)name; *c; c++) {
      h = (h << 4) + *c;
      h = (h ^ (h >> 28 << 4)) & 0x0fffffff;
    }
    if (!pf_word(sysv, &nb) || !nb || !pf_word(sysv + 4, &nc) || !pf_word(sysv + 8 + 4 * (h % nb), &i)) return -1;
    for (uint32_t left = nc; i && left; left--) {
      if (pf_same(sym, str, strsz, i, name)) return 1;
      if (!pf_word(sysv + 8 + 4 * (nb + i), &i)) return -1;
    }
    return 0;
  }
  uint32_t first, bloom, v;
  h = 5381;
  for (const unsigned char *c = (const unsigned char *)name; *c; c++) h = h * 33 + *c;
  if (!pf_word(gnu, &nb) || !nb || !pf_word(gnu + 4, &first) || !pf_word(gnu + 8, &bloom)) return -1;
  const uint32_t buckets = gnu + 16 + 4 * bloom, chain = buckets + 4 * nb;
  if (!pf_word(buckets + 4 * (h % nb), &i)) return -1;
  if (i < first) return 0;
  for (;; i++) {
    if (!pf_word(chain + 4 * (i - first), &v)) return -1;
    if ((v | 1) == (h | 1) && pf_same(sym, str, strsz, i, name)) return 1;
    if (v & 1) return 0;
  }
}
static int player_file(void) {  // 1 = the file can be read
  static int state = -1;
  static const char *const paths[] = {"/usr/lib/libplayerAPIs.so.1", "/lib/libplayerAPIs.so.1"};
  for (unsigned i = 0; state < 0 && i < sizeof paths / sizeof *paths; i++) {
    int fd = open(paths[i], O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) continue;
    if (!fstat(fd, &st) && st.st_size > (off_t)sizeof(Elf32_Ehdr) && st.st_size < 64 << 20) {
      void *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
      const Elf32_Ehdr *e = m;
      if (m != MAP_FAILED && !memcmp(e->e_ident, ELFMAG, SELFMAG) && e->e_ident[EI_CLASS] == ELFCLASS32 &&
          e->e_phentsize == sizeof(Elf32_Phdr) && !(e->e_phoff & 3) &&
          (uint64_t)e->e_phoff + (uint64_t)e->e_phnum * sizeof(Elf32_Phdr) <= (uint64_t)st.st_size) {
        pf.m = m;
        pf.n = st.st_size;
        pf.phn = e->e_phnum;
        pf.ph = (const Elf32_Phdr *)(pf.m + e->e_phoff);
        state = 1;
      } else if (m != MAP_FAILED)
        munmap(m, st.st_size);
    }
    close(fd);
  }
  if (state < 0) state = 0;
  return state;
}
static struct {
  void **slot;
  const char *name;
} player_wait[8];  // looked up by player_load()
static int player_waits, player_late;
// Does the library have this function? *slot gets it, now or (player_late) from player_load().
static int player_sym(void **slot, const char *name) {
  if (*slot) return 1;
  for (int i = 0; i < player_waits; i++)
    if (player_wait[i].slot == slot) return 1;
  if (player_late && player_waits < (int)(sizeof player_wait / sizeof *player_wait) && player_file() &&
      pf_defines(name) == 1) {
    player_wait[player_waits].slot = slot;
    player_wait[player_waits++].name = name;
    return 1;
  }
  void *h = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_LOCAL);
  if (h) *slot = dlsym(h, name);
  return *slot != NULL;
}
static void player_load(void) {
  if (!player_waits) return;
  const long long t = mono_ms();
  void *h = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!h) L("libplayerAPIs: %s", dlerror());
  for (int i = 0; i < player_waits; i++) {
    if (h) *player_wait[i].slot = dlsym(h, player_wait[i].name);
    if (!*player_wait[i].slot) L("libplayerAPIs: no %s", player_wait[i].name);
  }
  player_waits = 0;
  if (pf.m) {
    munmap((void *)pf.m, pf.n);
    pf.m = NULL;
  }
  L("libplayerAPIs loaded beside the browser, %lld ms", mono_ms() - t);
}

// ---- compressed audio (patch 0073) ----
// The renderer sends AAC, Opus and Dolby audio as they are, and LG's buffered player decodes them. NDL's game player
// takes only PCM, so this needs BUFFERSTREAM through NDL (webOS 5+). webOS 4's direct player takes AAC only, with
// media.opts "esaudio=on". The load message's audio part has the JSON keys SS4S sends (mariotaku/ss4s
// modules/webos/smp/src/smp_player.c, LGPL-3.0, keys only): "AAC" + aacInfo {channels, format "adts", frequency (kHz),
// profile}, "OPUS" + opusInfo {channels, sampleRate (kHz), streamHeader (OpusHead, base64)}. media.opts "esaudio=off":
// PCM; "esaudio=aac": AAC only.
static int es_ok;      // the launcher offers compressed audio (CN_MEDIA_ES_AUDIO set)
static int es_codecs;  // the codecs it offers, bit (1 << AUDIOCFG codec): 2 AAC, 4 Opus, 8 AC-3, 16 E-AC-3
static struct {
  int codec;
  char info[512];
} es_cur;
static void *es_obj;      // the current stream's player object while it plays compressed audio (for setVolume)
static int es_vol = 100;  // the page's volume for LG's player, 0..100
static int o_es_silent;   // compressed audio this stream's player can't take: dropped, the stream plays without sound
static long es_afeeds;
static _Bool (*smp_setvol)(void *, const char *);
static void b64(const unsigned char *in, size_t n, char *out, size_t outn) {
  static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0;
  for (size_t i = 0; i < n && o + 5 < outn; i += 3) {
    unsigned v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = t[v >> 18 & 63];
    out[o++] = t[v >> 12 & 63];
    out[o++] = i + 1 < n ? t[v >> 6 & 63] : '=';
    out[o++] = i + 2 < n ? t[v & 63] : '=';
  }
  out[o] = 0;
}
// LG's names for the AUDIOCFG codecs in a load message's "codec":{"audio":...}
static const char *es_name(int codec) {
  return codec == 1 ? "AAC" : codec == 2 ? "OPUS" : codec == 3 ? "AC3" : codec == 4 ? "AC3 PLUS" : "?";
}
static void es_audiocfg(const struct cn_audiocfg *c, const unsigned char *hdr) {
  uint32_t hl = c->header_len;
  if (c->channels < 1 || c->channels > 8 || c->rate < 8000 || c->rate > 96000) {
    L("audio cfg refused: %d ch %d Hz", c->channels, c->rate);
    return;
  }
  if (c->codec == 1) {
    snprintf(es_cur.info, sizeof es_cur.info,
             ",\"aacInfo\":{\"channels\":%d,\"format\":\"adts\",\"frequency\":%d,"
             "\"profile\":%d}",
             c->channels, c->rate / 1000, c->object_type);
  } else if (c->codec == 2) {
    char h64[200] = "";
    // OpusHead from WebM's CodecPrivate (19 bytes for stereo); anything else is left out
    if (hl >= 19 && !memcmp(hdr, "OpusHead", 8)) b64(hdr, hl, h64, sizeof h64);
    snprintf(es_cur.info, sizeof es_cur.info, ",\"opusInfo\":{\"channels\":%d,\"sampleRate\":%.1f%s%s%s}", c->channels,
             c->rate / 1000.0, h64[0] ? ",\"streamHeader\":\"" : "", h64, h64[0] ? "\"" : "");
  } else if (c->codec == 3) {
    // Dolby Digital (patch 0073): LG's player reads rate and channels from the sync frames; Kodi's webOS player sends
    // "AC3" without an info object (xbmc MediaPipelineWebOS.cpp, facts only)
    es_cur.info[0] = 0;
  } else if (c->codec == 4) {
    // Dolby Digital Plus: "AC3 PLUS" + ac3PlusInfo {channels, frequency (kHz)}, as Kodi sends it
    snprintf(es_cur.info, sizeof es_cur.info, ",\"ac3PlusInfo\":{\"channels\":%d,\"frequency\":%.1f}", c->channels,
             c->rate / 1000.0);
  } else {
    L("audio cfg: codec %d unknown", c->codec);
    return;
  }
  es_cur.codec = c->codec;
  L("audio cfg: %s %d Hz, %d ch, header %u bytes", es_name(c->codec), c->rate, c->channels, hl);
}
static void smp_volume(void *obj, int vol, const char *why) {
  if (!obj || !smp_setvol) return;
  char m[96];
  snprintf(m, sizeof m, "{\"volume\":%d,\"ease\":{\"duration\":0,\"type\":\"Linear\"}}", vol);
  const char *prev = crumb;
  long prev_since = crumb_since;
  CRUMB("StarfishMediaAPIs::setVolume");
  _Bool r = smp_setvol(obj, m);
  crumb = prev;
  crumb_since = prev_since;
  L("smp setVolume %d (%s) = %d", vol, why, r);
}
// ---- A stream opened while the page is paused (patch 0099) ----
// NDL starts LG's player as soon as it has loaded, and it shows frames until it runs out of them: with enough frames to
// get a picture at all (a decoder wants a dozen or more after the wanted one) a paused video ran on by those frames.
// The renderer says PLAY 0 before the OPEN of such a stream. Then the player is muted, runs until it reports its first
// position (the wanted frame is on the screen), is paused, and plays on from there at PLAY 1.
enum { HOLD_NO = 0, HOLD_WAIT = 1, HOLD_PAUSED = 2 };
static pthread_mutex_t hold_mu = PTHREAD_MUTEX_INITIALIZER;
static int hold_enabled;
static int hold;        // HOLD_* of the current stream
static void *hold_obj;  // its player object
static _Bool (*smp_pause)(void *), (*smp_play)(void *);
static void es_apply_volume(const char *why) { smp_volume(es_obj, hold ? 0 : es_vol, why); }
static void es_audio_feed(const char *player, const char *msg, const char *result) {
  ++es_afeeds;
  if (es_afeeds <= 3) L("%s audio feed %ld: %s -> %s", player, es_afeeds, msg, result ? result : "?");
  // A volume set before loading finished may be lost, including on muted previews.
  if (es_vol != 100 && (es_afeeds == 1 || es_afeeds == 10 || es_afeeds == 50 || es_afeeds == 200))
    es_apply_volume("again");
}
static int pause_symbols(void) {
  return player_sym((void **)&smp_pause, "_ZN17StarfishMediaAPIs5PauseEv") &&
         player_sym((void **)&smp_play, "_ZN17StarfishMediaAPIs4PlayEv");
}
static int hold_setup(const char *opts) {
  int ok = !strstr(opts, "hold=off") && pause_symbols();
  if (ok) player_sym((void **)&smp_setvol, "_ZN17StarfishMediaAPIs9setVolumeEPKc");
  L("paused videos: %s", ok ? "LG's player is paused at the wanted frame" : "not held");
  if (ok) setenv("CN_NDL_HOLD", "1", 1);
  return ok;
}
// LG's player starts at full volume and may lose a volume set before it has finished loading, although setVolume
// returns
// 1. So the volume is set again at "load completed" (0x16) and at the first position (0), when the sound starts. The
// events come on LG's thread; the main thread sets the volume, at the next frame or within 20 ms (vol_wait).
enum { VOL_LOADED = 1, VOL_PLAYING = 2 };
static int vol_seen, vol_due;  // VOL_*: events of the current stream, events the main thread hasn't answered yet
static long long vol_since;    // when the current stream's player was loaded (mono_ms)
static void vol_event(int type) {
  int bit = type == 0x16 ? VOL_LOADED : type == 0 ? VOL_PLAYING : 0;
  if (bit && !(__sync_fetch_and_or(&vol_seen, bit) & bit)) __sync_fetch_and_or(&vol_due, bit);
}
static void vol_reset(void) {
  __sync_lock_test_and_set(&vol_seen, 0);
  __sync_lock_test_and_set(&vol_due, 0);
  vol_since = mono_ms();
}
static void vol_answer(void) {
  int due = __sync_fetch_and_and(&vol_due, 0);
  if (!due) return;
  const char *why = due & VOL_PLAYING ? "playing" : "loaded";
  if (es_obj)
    es_apply_volume(why);
  else if (hold && hold_obj)
    smp_volume(hold_obj, 0, why);  // PCM is scaled in the renderer; only a paused page is muted here
}
// how long the main loop may sleep: short while a new stream's player hasn't started yet
static int vol_wait(void) {
  return (es_obj || hold_obj) && !(vol_seen & VOL_PLAYING) && mono_ms() - vol_since < 5000 ? 20 : 1000;
}
// An error event (0x12, 0x13) before the first position: LG's player can't play this stream. The event comes on LG's
// thread, and load_watch() answers it.
static volatile int load_failed;
static void load_event(int type) {
  if ((type == 0x12 || type == 0x13) && !(vol_seen & VOL_PLAYING)) load_failed = 1;
}
// a new stream's player object is there (after Load): mute it when the page is paused
static void hold_begin(void *obj) {
  pthread_mutex_lock(&hold_mu);
  if (hold) {
    hold_obj = obj;
    smp_volume(obj, 0, "paused");
  }
  pthread_mutex_unlock(&hold_mu);
}
static void hold_shown(void) {  // LG's thread: the player reported a position
  pthread_mutex_lock(&hold_mu);
  if (hold == HOLD_WAIT && hold_obj) {
    int paused = smp_pause(hold_obj);
    if (paused) hold = HOLD_PAUSED;
    L("paused video: picture is there, pause = %d", paused);
  }
  pthread_mutex_unlock(&hold_mu);
}
static void hold_release(void) {
  pthread_mutex_lock(&hold_mu);
  int was = hold;
  void *obj = hold_obj;
  hold = HOLD_NO;
  if (was && obj) {
    smp_volume(obj, es_obj ? es_vol : 100, "play");
    if (was == HOLD_PAUSED && !smp_play(obj)) tell(cur_owner, CN_FEED_STALL);
  }
  pthread_mutex_unlock(&hold_mu);
}
// Hold an active player immediately. Before the first position, let LG
// decode the preview frame just as it does for a paused OPEN.
static void hold_on_state(int playing) {
  if (!hold_enabled || !smp_self || !smp_pause || !smp_play || live || playback_rate.refill_paused) return;
  if (playing) {
    hold_release();
    return;
  }
  pthread_mutex_lock(&hold_mu);
  if (!hold) {
    int shown = __atomic_load_n(&vol_seen, __ATOMIC_ACQUIRE) & VOL_PLAYING;
    // If LG isn't ready yet, keep the preview muted and retry on position.
    int paused = shown && smp_pause(smp_self);
    hold = paused ? HOLD_PAUSED : HOLD_WAIT;
    hold_obj = smp_self;
    smp_volume(hold_obj, 0, "paused");
    tell(cur_owner, CN_HOLD_PENDING);
  }
  pthread_mutex_unlock(&hold_mu);
}
static void hold_end(void) {  // before the player object goes away
  pthread_mutex_lock(&hold_mu);
  hold = HOLD_NO;
  hold_obj = NULL;
  pthread_mutex_unlock(&hold_mu);
}
// ---- HDR (patch 0077) ----
// LG's buffered player switches the panel to HDR10 or HLG when the decoder finds HDR in the bitstream (HEVC) or when
// StarfishMediaAPIs::setHdrInfo tells it right after Load. VP9 and AV1 carry HDR only in their container, so they need
// the call. Keys and units as in Kodi's webOS player (xbmc MediaPipelineWebOS.cpp SetHDR, facts only): primaries in
// 0.00002 steps in G, B, R order, luminance in 0.0001 cd/m2, light levels in cd/m2. Some TVs crash on HDR info without
// a mastering display, so a stream without one gets a typical one (BT.2020 primaries, D65, 1000 / 0.005 cd/m2).
// media.opts "hdr=off" turns it all off.
static int hdr_ok;  // the launcher passes HDR on (CN_MEDIA_HDR set)
static _Bool (*smp_sethdr)(void *, const char *);
static char hdr_cur[768];
static void hdr_json(const struct cn_hdrcfg *h, char *out, size_t n) {
  const int pq = h->transfer == 16;
  // a mastering display without usable numbers counts as none
  const int mdcv = h->has_mdcv && h->max_lum > 0 && h->gx > 0 && h->bx > 0 && h->rx > 0 && h->wx > 0;
  const float gx = mdcv ? h->gx : 0.170f, gy = mdcv ? h->gy : 0.797f, bx = mdcv ? h->bx : 0.131f,
              by = mdcv ? h->by : 0.046f, rx = mdcv ? h->rx : 0.708f, ry = mdcv ? h->ry : 0.292f,
              wx = mdcv ? h->wx : 0.3127f, wy = mdcv ? h->wy : 0.3290f, lmax = mdcv ? h->max_lum : 1000.f,
              lmin = mdcv ? h->min_lum : 0.005f;
  char cll[96] = "";
  if (h->has_clli && h->max_cll > 0)
    snprintf(cll, sizeof cll, ",\"maxContentLightLevel\":%d,\"maxPicAverageLightLevel\":%d", (int)(h->max_cll + 0.5f),
             (int)(h->max_fall + 0.5f));
#define R5(v) ((int)((v) * 50000.f + 0.5f))
  snprintf(
      out, n,
      "{\"hdrType\":\"%s\",\"sei\":{\"displayPrimariesX0\":%d,\"displayPrimariesY0\":%d,\"displayPrimariesX1\":%d,"
      "\"displayPrimariesY1\":%d,\"displayPrimariesX2\":%d,\"displayPrimariesY2\":%d,\"whitePointX\":%d,"
      "\"whitePointY\":%d,"
      "\"minDisplayMasteringLuminance\":%d,\"maxDisplayMasteringLuminance\":%d%s},"
      "\"vui\":{\"transferCharacteristics\":%d,\"colorPrimaries\":%d,\"matrixCoeffs\":%d,\"videoFullRangeFlag\":%s}}",
      pq ? "HDR10" : "HLG", R5(gx), R5(gy), R5(bx), R5(by), R5(rx), R5(ry), R5(wx), R5(wy),
      (int)(lmin * 10000.f + 0.5f), (int)(lmax * 10000.f + 0.5f), cll, h->transfer, h->primaries, h->matrix,
      h->full_range ? "true" : "false");
#undef R5
}
static void hdr_apply(void *self, const char *why) {
  if (!self || !smp_sethdr || !hdr_cur[0]) return;
  const char *prev = crumb;
  long prev_since = crumb_since;
  CRUMB("StarfishMediaAPIs::setHdrInfo");
  _Bool r = smp_sethdr(self, hdr_cur);
  crumb = prev;
  crumb_since = prev_since;
  L("smp setHdrInfo (%s) = %d: %s", why, r, hdr_cur);
}
// ---- Dolby Vision (patch 0087) ----
// LG's buffered player decodes Dolby Vision when the load message says so: "DolbyHdrInfo" next to "codec", with the
// profile as a number, "trackType" "single" (one layer) and "encryptionType" "clear"; the codec stays "H265". Without
// it the same stream plays as its HDR10/HLG base layer (profile 8) or with wrong colours (profile 5). Keys as Kodi's
// webOS player sends them (xbmc MediaPipelineWebOS.cpp, facts only).
static int dovi_profile;
// At startup, after es_setup: HDR info needs BUFFERSTREAM through NDL (cn_smp_load) and setHdrInfo.
static void hdr_setup(const char *opts) {
  if (strstr(opts, "hdr=off")) {
    L("hdr: off (media.opts)");
    return;
  }
  if (ndl_mode != 2 || !smp_buffer || !smp_has_feed()) {
    L("hdr: off (needs LG's buffered player, webOS 5+)");
    return;
  }
  if (!player_sym((void **)&smp_sethdr, "_ZN17StarfishMediaAPIs10setHdrInfoEPKc")) {
    L("hdr: off (no StarfishMediaAPIs::setHdrInfo)");
    return;
  }
  hdr_ok = 1;
  setenv("CN_MEDIA_HDR", "1", 1);  // run.sh decides CN_TV_HDR from this and the TV's own HDR support
  L("hdr: setHdrInfo available");
}
// libplayerAPIs has Feed under the C++11 string ABI name, so cn_smp_load switches NDL's loads to BUFFERSTREAM
static int smp_has_feed(void) {
  static void *feed;
  return player_sym(&feed, "_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc");
}
// At startup: compressed audio needs BUFFERSTREAM through NDL (cn_smp_load: the C++11 Feed) and setVolume.
static void es_setup(const char *opts) {
  if (ndl_mode != 2 || !smp_buffer || strstr(opts, "esaudio=off")) {
    L("compressed audio: off");
    return;
  }
  if (!smp_has_feed()) {
    L("compressed audio: off (no C++11 Feed)");
    return;
  }
  if (!player_sym((void **)&smp_setvol, "_ZN17StarfishMediaAPIs9setVolumeEPKc")) {
    L("compressed audio: off (no StarfishMediaAPIs::setVolume)");
    return;
  }
  es_ok = 1;
  // Dolby Digital and Dolby Digital Plus (patch 0073): the TV decodes both itself or passes them on to a sound bar.
  // Chromium has no decoder for them. media.opts "dolby=off" turns them off: sites then pick another audio track, and a
  // Dolby-only file plays without sound.
  const int aac_only = strstr(opts, "esaudio=aac") != NULL, dolby = !aac_only && !strstr(opts, "dolby=off");
  const char *codecs = aac_only ? "aac" : dolby ? "aac,opus,ac3,eac3" : "aac,opus";
  es_codecs = aac_only ? 1 << 1 : 1 << 1 | 1 << 2 | (dolby ? 1 << 3 | 1 << 4 : 0);
  setenv("CN_MEDIA_ES_AUDIO", codecs, 1);
  L("compressed audio: %s", codecs);
}
// The direct player (webOS 4, sf_open): AAC only, and only with media.opts "esaudio=on" until a webOS 4 TV has
// confirmed the sound (issue #37). Needs setVolume too, so muted pages stay muted.
static void es_setup_direct(const char *opts) {
  if (!strstr(opts, "esaudio=on")) {
    L("compressed audio: off (direct player; media.opts esaudio=on tries AAC)");
    return;
  }
  void *h = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_LOCAL);
  if (h) *(void **)&smp_setvol = dlsym(h, "_ZN17StarfishMediaAPIs9setVolumeEPKc");
  if (!smp_setvol) {
    L("compressed audio: off (direct player: no StarfishMediaAPIs::setVolume)");
    return;
  }
  es_ok = 1;
  es_codecs = 1 << 1;
  setenv("CN_MEDIA_ES_AUDIO", "aac", 1);
  L("compressed audio: aac (direct player, esaudio=on)");
}
static int smp_json_int(const char *s, const char *key, int def) {
  char pat[64];
  snprintf(pat, sizeof pat, "\"%s\":", key);
  const char *p = strstr(s, pat);
  return p ? atoi(p + strlen(pat)) : def;
}
static void smp_json_str(const char *s, const char *key, char *out, size_t n) {
  char pat[64];
  snprintf(pat, sizeof pat, "\"%s\":\"", key);
  const char *p = strstr(s, pat);
  out[0] = 0;
  if (!p) return;
  p += strlen(pat);
  size_t i = 0;
  while (p[i] && p[i] != '"' && i + 1 < n) {
    out[i] = p[i];
    i++;
  }
  out[i] = 0;
}
static char *smp_buffer_payload(const char *in) {
  char vcodec[16], acodec[16], win[64], app[128];
  const char *v = strstr(in, "\"codec\":{");
  smp_json_str(v ? v : in, "video", vcodec, sizeof vcodec);
  smp_json_str(v ? v : in, "audio", acodec, sizeof acodec);
  smp_json_str(in, "windowId", win, sizeof win);
  smp_json_str(in, "appId", app, sizeof app);
  // adaptiveStreaming max size: the largest picture the decoder is set up for. Not the first picture's size: a page may
  // start at 426x240 and switch to 1080p in the same stream. NDL sends 1920x1080 or more; take the larger of that and
  // the stream's own size.
  int w = smp_json_int(in, "videoWidth", 1920), h = smp_json_int(in, "videoHeight", 1080);
  const char *as = strstr(in, "\"adaptiveStreaming\":");
  int mw = as ? smp_json_int(as, "maxWidth", 1920) : 1920, mh = as ? smp_json_int(as, "maxHeight", 1080) : 1080;
  if (mw < 1920) mw = 1920;
  if (mh < 1080) mh = 1080;
  if (w < mw) w = mw;
  if (h < mh) h = mh;
  const char *ps = strstr(in, "\"pcmInfo\":");
  int rate = ps ? smp_json_int(ps, "sampleRate", 1) : 1;
  static const double khz[] = {48, 48, 44.1, 32, 24, 16, 12, 8, 22.05};
  double k = (rate >= 0 && rate <= 8) ? khz[rate] : 48;
  if (!vcodec[0]) return NULL;
  char aud[64] = "", pcm[sizeof es_cur.info] = "";
  if (es_cur.codec && acodec[0]) {
    // compressed audio (patch 0073): the stream's own codec instead of PCM
    snprintf(aud, sizeof aud, ",\"audio\":\"%s\"", es_name(es_cur.codec));
    snprintf(pcm, sizeof pcm, "%s", es_cur.info);
  } else if (acodec[0]) {
    snprintf(aud, sizeof aud, ",\"audio\":\"%s\"", acodec);
    snprintf(pcm, sizeof pcm,
             ",\"pcmInfo\":{\"channelMode\":\"stereo\",\"format\":\"S16LE\",\"sampleRate\":%.2f,"
             "\"bitsPerSample\":16,\"layout\":\"interleaved\"}",
             k);
  }
  char dovi[96] = "";
  if (dovi_profile && !strcmp(vcodec, "H265"))
    snprintf(dovi, sizeof dovi,
             "\"DolbyHdrInfo\":{\"encryptionType\":\"clear\",\"profileId\":%d,\"trackType\":\"single\"},",
             dovi_profile);
  char *out = malloc(4096);
  if (!out) return NULL;
  snprintf(
      out, 4096,
      "{\"args\":[{\"mediaTransportType\":\"BUFFERSTREAM\",\"option\":{\"appId\":\"%s\",\"windowId\":\"%s\","
      "\"externalStreamingInfo\":{\"contents\":{%s\"codec\":{\"video\":\"%s\"%s},"
      "\"esInfo\":{\"pauseAtDecodeTime\":true,\"ptsToDecode\":%lld,\"seperatedPTS\":true},\"format\":\"RAW\","
      "\"provider\":\"Chrome\""
      "%s},"
      "\"streamQualityInfo\":true,\"audioSync\":true,\"streamQualityInfoCorruptedFrame\":true,"
      "\"streamQualityInfoNonFlushable\":true,"
      "\"restartStreaming\":false,\"bufferingCtrInfo\":{\"bufferMaxLevel\":0,\"bufferMinLevel\":0,\"preBufferByte\":0,"
      "\"qBufferLevelAudio\":0,\"qBufferLevelVideo\":0,\"srcBufferLevelAudio\":{\"minimum\":1,\"maximum\":1048576},"
      "\"srcBufferLevelVideo\":{\"minimum\":1,\"maximum\":8388608}}},"
      "%s\"needAudio\":false,\"queryPosition\":false,"
      "\"adaptiveStreaming\":{\"audioOnly\":false,\"maxWidth\":%d,\"maxHeight\":%d,\"maxFrameRate\":60}}}]}",
      app, win, dovi, vcodec, aud, start_ns(), pcm,
      playback_rate.hardware_rate ? "\"seekMode\":\"keep-rate\",\"transmission\":{\"trickType\":\"client-side\"}," : "",
      w, h);
  return out;
}
_Bool cn_smp_load(void *self, const char *payload, void (*cb)(int, long long, const char *)) {
  static smp_load_fn real;
  if (!real) {
    void *h = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_LOCAL);
    if (h) *(void **)&real = dlsym(h, "_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_E");
    if (!real) {
      L("smp: libplayerAPIs Load not found (%s)", dlerror());
      return 0;
    }
  }
  CRUMB("cn_smp_load (rewriting NDL's load message)");
  const char *msg = payload ? payload : "";
  char *c = NULL;
  smp_feeds_logged = 0;
  smp_pts_scale = 1;
  // BUFFERSTREAM needs cn_smp_feed (ns timestamps). It only gets NDL's feeds when libplayerAPIs has Feed under the
  // C++11 string ABI name we export; an older library (other webOS releases) would leave the feeds in ms with a
  // BUFFERSTREAM load. Then keep NDL's own player.
  if (smp_buffer && !live && smp_has_feed() && (c = smp_buffer_payload(msg))) {
    L("smp load from NDL: %s", msg);
    msg = c;
    smp_pts_scale = 1000000;  // ms -> ns
  }
  L("smp load%s: %s", c ? " (BUFFERSTREAM)" : " (NDL's game player)", msg);
  CRUMB("StarfishMediaAPIs::Load (from NDL_DirectMediaLoad)");
  _Bool r = real(self, msg, cb);
  CRUMB("NDL_DirectMediaLoad (after StarfishMediaAPIs::Load)");
  L("smp load = %d", r);
  smp_self = c && r ? self : NULL;
  if (!smp_self) start_sub = start_ms;
  hdr_apply(smp_self, "load");  // patch 0077: after Load, as Kodi does
  es_obj = es_cur.codec ? smp_self : NULL;
  if (smp_self) hold_begin(self);
  free(c);
  return r;
}

// The NDL hook runs inside the corresponding DirectVideo/AudioPlay call.
enum { FEED_UNKNOWN, FEED_OK, FEED_FULL };
static _Thread_local int ndl_feed_result;

// StarfishMediaAPIs::Feed returns a std::string: on 32-bit ARM the caller passes the return slot first, then `this`.
// Exported like Load above, so NDL's per-frame Feed lands here: it logs the first feeds of a stream and, for
// BUFFERSTREAM, scales "pts" (ms from NDL) to ns.
typedef void (*smp_feed_fn)(void *, void *, const char *);
__attribute__((visibility("default"))) void cn_smp_feed(void *ret, void *self, const char *payload) __asm__(
    "_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc");
void cn_smp_feed(void *ret, void *self, const char *payload) {
  static smp_feed_fn real;
  if (!real) {
    void *h = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_LOCAL);
    if (h) *(void **)&real = dlsym(h, "_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc");
    if (!real) {
      L("smp: libplayerAPIs Feed not found (%s)", dlerror());
      abort();
    }
  }
  char buf[256];
  const char *msg = payload;
  const char *p = payload ? strstr(payload, "\"pts\":") : NULL;
  if (p && smp_pts_scale != 1) {
    long long pts = atoll(p + 6);
    const char *e = p + 6;
    while (*e == '-' || (*e >= '0' && *e <= '9')) e++;
    int n = snprintf(buf, sizeof buf, "%.*s\"pts\":%lld%s", (int)(p - payload), payload, pts * smp_pts_scale, e);
    if (n > 0 && n < (int)sizeof buf) msg = buf;
  }
  real(ret, self, msg);
  // the result is a libstdc++ std::string (C++11 ABI): its first word points at the characters
  const char *res = ret ? *(const char *const *)ret : NULL;
  if (self == smp_self && smp_pts_scale != 1 && res && strstr(res, "BufferFull")) {
    ndl_feed_result = FEED_FULL;
    return;
  }
  static int bad_logged;
  int ok = res && strstr(res, "Ok");
  if (self == smp_self && ok && ndl_feed_result != FEED_FULL) ndl_feed_result = FEED_OK;
  if (es_obj && es_obj == self && strstr(msg, "\"esData\":2")) es_audio_feed("smp", msg, res);
  if (smp_feeds_logged < 6) {
    smp_feeds_logged++;
    L("smp feed: %s -> %s", msg, res ? res : "?");
  } else if (!ok && bad_logged < 20) {
    bad_logged++;
    L("smp feed not ok: %s -> %s", msg, res ? res : "?");
  }
}

// ---- Wayland: one exported VIDEO window for the app's lifetime ----
static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_webos_foreign *foreign;
static struct wl_webos_exported *exported;
static char window_id[128];
static int geom_x, geom_y, geom_w, geom_h, src_w = 1920, src_h = 1080;

// Keep the generated v1 bind and its proxy version tracking on newer webOS.
// webOS 3 only exports the original constructor. Both launcher globals request
// v1 on the wire, and cnrun never queries the resulting proxy's version.
static void *bind_v1(struct wl_registry *r, uint32_t name, const struct wl_interface *iface) {
  __typeof__(&wl_proxy_marshal_constructor_versioned) versioned =
      dlsym(RTLD_DEFAULT, "wl_proxy_marshal_constructor_versioned");
  if (versioned) return versioned((struct wl_proxy *)r, WL_REGISTRY_BIND, iface, 1u, name, iface->name, 1u, NULL);
  return wl_proxy_marshal_constructor((struct wl_proxy *)r, WL_REGISTRY_BIND, iface, name, iface->name, 1u, NULL);
}

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  if (!strcmp(iface, "wl_compositor"))
    comp = bind_v1(r, name, &wl_compositor_interface);
  else if (!strcmp(iface, "wl_webos_foreign"))
    foreign = bind_v1(r, name, &wl_webos_foreign_interface);
}
static void reg_remove_noop(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener reg_l = {reg_global, reg_remove_noop};
static void exp_id(void *d, struct wl_webos_exported *e, const char *id, uint32_t type) {
  snprintf(window_id, sizeof window_id, "%s", id);
  L("exported window id %s", id);
}
static const struct wl_webos_exported_listener exp_l = {exp_id};

// ---- does the compositor accept wl_webos_exported.set_property? ----
// LG's protocol has wl_webos_foreign at version 1, but the wl_webos_exported it creates has set_property and
// set_crop_region "since 2". A new object gets its parent's version, so strictly our exported window is version 1
// and set_property is invalid. webOS 10's LSM accepts it anyway (and needs mute=off to show the picture); a
// compositor that checks versions, as libwayland-server does ("invalid method 3 (since 1 < 2)"), ends
// the client's connection: Chrome closed right after its splash. So test it once on a throwaway connection before
// Chrome starts. Result in $CN_EXPORTED_SET_PROPERTY (1/0): Chrome (patch 0025) and place_video() follow it.
static int exported_set_property = 1;
struct probe {
  struct wl_compositor *c;
  struct wl_webos_foreign *f;
  int id;
};
static void probe_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  struct probe *p = d;
  if (!strcmp(iface, "wl_compositor"))
    p->c = bind_v1(r, name, &wl_compositor_interface);
  else if (!strcmp(iface, "wl_webos_foreign"))
    p->f = bind_v1(r, name, &wl_webos_foreign_interface);
}
static const struct wl_registry_listener probe_reg_l = {probe_global, reg_remove_noop};
static void probe_id(void *d, struct wl_webos_exported *e, const char *id, uint32_t type) {
  ((struct probe *)d)->id = 1;
}
static const struct wl_webos_exported_listener probe_exp_l = {probe_id};
static int probe_set_property(void) {
  struct wl_display *d = wl_display_connect(NULL);
  if (!d) {
    L("probe: wl_display_connect failed");
    return 0;
  }
  struct probe p;
  memset(&p, 0, sizeof p);
  wl_registry_add_listener(wl_display_get_registry(d), &probe_reg_l, &p);
  int ok = 0;
  if (wl_display_roundtrip(d) >= 0 && p.c && p.f) {
    struct wl_surface *s = wl_compositor_create_surface(p.c);
    struct wl_webos_exported *e =
        wl_webos_foreign_export_element(p.f, s, WL_WEBOS_FOREIGN_WEBOS_EXPORTED_TYPE_VIDEO_OBJECT);
    wl_webos_exported_add_listener(e, &probe_exp_l, &p);
    for (int i = 0; i < 50 && !p.id; i++)
      if (wl_display_roundtrip(d) < 0) break;
    wl_webos_exported_set_property(e, "mute", "on");  // a real property; this throwaway window shows nothing
    ok = wl_display_roundtrip(d) >= 0;
    L("probe: window id %s, set_property %s%s", p.id ? "assigned" : "none", ok ? "accepted" : "refused, error ",
      ok ? "" : strerror(wl_display_get_error(d)));
    if (ok) {
      wl_webos_exported_destroy(e);
      wl_surface_destroy(s);
      wl_display_roundtrip(d);
    }
  } else {
    L("probe: no wl_compositor/wl_webos_foreign");
  }
  wl_display_disconnect(d);
  return ok;
}

static void place_video(void) {
  if (!exported) return;
  int x = geom_x, y = geom_y, w = geom_w, h = geom_h;
  if (w <= 0 || h <= 0) {
    x = 0;
    y = 0;
    w = 1920;
    h = 1080;
  }  // no geometry yet: full panel
  struct wl_region *s = wl_compositor_create_region(comp);
  wl_region_add(s, 0, 0, src_w, src_h);
  struct wl_region *d = wl_compositor_create_region(comp);
  wl_region_add(d, x, y, w, h);
  wl_webos_exported_set_exported_window(exported, s, d);
  // neva's WebOSForeignVideoWindow::SetVisibility(true): the video plane stays hidden until "mute" is off
  if (exported_set_property) wl_webos_exported_set_property(exported, "mute", "off");
  wl_region_destroy(s);
  wl_region_destroy(d);
  wl_display_flush(dpy);
  L("video plane src %dx%d -> %d,%d %dx%d", src_w, src_h, x, y, w, h);
}

static int wayland_up(void) {
  if (window_id[0]) return 1;
  if (!dpy && !(dpy = wl_display_connect(NULL))) {
    L("wl_display_connect failed");
    return 0;
  }
  struct wl_registry *reg = wl_display_get_registry(dpy);
  wl_registry_add_listener(reg, &reg_l, NULL);
  wl_display_roundtrip(dpy);
  if (!comp || !foreign) {
    L("no wl_compositor/wl_webos_foreign");
    return 0;
  }
  struct wl_surface *vs = wl_compositor_create_surface(comp);
  exported = wl_webos_foreign_export_element(foreign, vs, WL_WEBOS_FOREIGN_WEBOS_EXPORTED_TYPE_VIDEO_OBJECT);
  wl_webos_exported_add_listener(exported, &exp_l, NULL);
  for (int i = 0; i < 50 && !window_id[0]; i++) wl_display_roundtrip(dpy);
  if (!window_id[0]) {
    L("no exported window id");
    return 0;
  }
  return 1;
}

static const char *app_id;
static char chrome_window_id[128];
static int winid_fd = -1;

// ---- LG's buffered player, driven by the launcher itself ("direct player") ----
// webOS 4's NDL (API 1) takes frames without timestamps, and its picture came in bursts of
// frames. On webOS 4 the launcher therefore drives LG's buffered player itself, the way LG's own
// browser plays MSE video: StarfishMediaAPIs (libplayerAPIs) with a BUFFERSTREAM load and timestamped feeds, and
// the picture placed with LG's app switching control block (ACB, libAcbAPI), because webOS 4's compositor has no
// exported video windows. webOS 5+ get the same player through NDL (cn_smp_load above); media.opts "smp=direct"
// uses this path there too (tests), with the exported window instead of ACB.
// Where the steps come from (no code is taken from either):
// - the ACB calls and their order (create, initialize, setMediaId before Load, setSinkType + setState LOADED and
//   Play at "load completed", setDisplayWindow, setState PLAYING at the first feed, UNLOADED after Unload):
//   SS4S (mariotaku/ss4s, LGPL-3.0) modules/webos/smp/src/smp_resource_acb.c and smp_player.c, and webosbrew's
//   media guide (webOS 4 places the video with ACB). ACB types: webosbrew/webos-userland (Unlicense).
// - that the player object is larger than the public header declares, and that Unload can take a long time:
//   Wren (sostk/webos-wpe-browser, GPL-3.0) browser/lg_media_player.cpp, which drives the same player.
// The load message is cn_smp_load's webOS 5+ one, without a window id on webOS 4.
// Member functions are called as plain functions with `this` first (ARM EABI); Feed returns a std::string through a
// hidden result slot (r0), as in cn_smp_feed.
static struct {
  void (*ctor)(void *, const char *), (*dtor)(void *), (*feed)(void *, void *, const char *);
  const char *(*media_id)(void *);
  _Bool (*fg)(void *), (*play)(void *), (*eos)(void *), (*unload)(void *);
  _Bool (*load)(void *, const char *, void (*)(int, long long, const char *));
  long (*acb_create)(void);
  _Bool (*acb_init)(long, int, const char *, void (*)(long, long, long, long, long, const char *));
  _Bool (*acb_media_id)(long, const char *), (*acb_sink)(long, int);
  int (*acb_vdata)(long, const char *, long *), (*acb_adata)(long, const char *, long *);
  int (*acb_state)(long, int, int, long *), (*acb_window)(long, long, long, long, long, _Bool, long *);
  int (
      *acb_crop)(long, long, long, long, long, long, long, long, long, _Bool, long *);  // source rect, then screen rect
  void (*acb_destroy)(long);
} sf;
enum { SF_OFF, SF_ACB, SF_WINDOW };
static int sf_mode;  // how the direct player places the picture; SF_OFF: NDL as before
static int sf_bad;   // the direct player failed in this session: later streams use NDL
static pthread_mutex_t sf_mu = PTHREAD_MUTEX_INITIALIZER;
static void *sf_api;  // the current stream's player object, NULL when none
static long sf_acb;   // its ACB id (SF_ACB)
static int sf_audio, sf_fed, sf_feeds_logged, sf_events_logged;
static volatile int sf_ready, sf_acb_playing;  // "load completed" seen; ACB told PLAYING (only after LOADED: ACB
                                               // answers "Invalid State" to PLAYING before it)
// webOS 3: the same player and ACB calls, but Feed returns the older std::string (one pointer to counted text). It is
// watched (sf_guard): a player that reports an error or never finishes loading ends hardware video for the session
// (sf_watch), and the renderer goes on in software. The first stream leaves "trying" in data/hwvideo.state until it has
// played for a while or was closed: a start that finds it (the TV or the launcher hung) doesn't use this player until
// the next version, and neither does one after a failure (it costs the running video a decode error, patch 0039). Then
// webOS 3.4 has software video (no NDL there), and 3.9 NDL's game player. media.opts
// "hwvideo=on" tries again after a failure, "smp=ndl" keeps NDL's player on 3.9.
static int sf_old_text, sf_guard;
static void (*sf_text_free)(void *);
static volatile int sf_err;      // the player reported an error
static int sf_tries, sf_placed;  // frames offered to the current stream's player; placed again once it was ready
static long long sf_first_ms;    // when the first one was offered
enum { HV_NONE, HV_NEW, HV_TRYING, HV_OK };
static int hv_state;  // HV_NONE: not kept (webOS 4 and newer)
static char hv_path[700];
static void hv_note(int state, const char *text);
enum { SF_LOAD_TIMEOUT_MS = 8000 };
static int sf_late(void) { return !sf_ready && sf_tries >= 15 && mono_ms() - sf_first_ms > SF_LOAD_TIMEOUT_MS; }
static unsigned char *sf_blocks[4];  // player objects; never freed (a late callback may still refer to one)
static int sf_next_block;

// Looks up everything the direct player needs; any missing symbol leaves it off. acb: also libAcbAPI.
static int sf_setup(int acb, int old_text) {
  void *p = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_GLOBAL);
  if (!p) {
    L("direct player: %s", dlerror());
    return 0;
  }
  // dlsym on the library's handle, not RTLD_DEFAULT: the launcher exports Load and Feed itself (cn_smp_load/feed)
#define F(v, n)                     \
  do {                              \
    *(void **)&sf.v = dlsym(p, n);  \
    if (!sf.v) {                    \
      L("direct player: no %s", n); \
      return 0;                     \
    }                               \
  } while (0)
  F(ctor, "_ZN17StarfishMediaAPIsC1EPKc");
  F(dtor, "_ZN17StarfishMediaAPIsD1Ev");
  F(media_id, "_ZN17StarfishMediaAPIs10getMediaIDEv");
  F(fg, "_ZN17StarfishMediaAPIs16notifyForegroundEv");
  F(load, "_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_E");
  *(void **)&sf.feed = dlsym(p, "_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc");
  if (!sf.feed && old_text && (*(void **)&sf_text_free = dlsym(p, "_ZNSsD1Ev"))) {
    *(void **)&sf.feed = dlsym(p, "_ZN17StarfishMediaAPIs4FeedEPKc");
    sf_old_text = sf.feed != NULL;
  }
  if (!sf.feed) {
    L("direct player: no StarfishMediaAPIs::Feed%s", old_text ? "" : " for the C++11 string");
    return 0;
  }
  F(play, "_ZN17StarfishMediaAPIs4PlayEv");
  F(eos, "_ZN17StarfishMediaAPIs7pushEOSEv");
  F(unload, "_ZN17StarfishMediaAPIs6UnloadEv");
#undef F
  if (!acb) return 1;
  void *a = dlopen("libAcbAPI.so.1", RTLD_NOW | RTLD_GLOBAL);
  if (!a) {
    L("direct player: %s", dlerror());
    return 0;
  }
#define A(v, n)                     \
  do {                              \
    *(void **)&sf.v = dlsym(a, n);  \
    if (!sf.v) {                    \
      L("direct player: no %s", n); \
      return 0;                     \
    }                               \
  } while (0)
  A(acb_create, "AcbAPI_create");
  A(acb_init, "AcbAPI_initialize");
  A(acb_media_id, "AcbAPI_setMediaId");
  A(acb_sink, "AcbAPI_setSinkType");
  A(acb_state, "AcbAPI_setState");
  A(acb_window, "AcbAPI_setDisplayWindow");
  A(acb_destroy, "AcbAPI_destroy");
  A(acb_vdata, "AcbAPI_setMediaVideoData");
#undef A
  *(void **)&sf.acb_adata = dlsym(a, "AcbAPI_setMediaAudioData");  // not on every firmware
  *(void **)&sf.acb_crop = dlsym(a, "AcbAPI_setCustomDisplayWindow");
  return 1;
}

// Calls Feed and copies its answer. The std::string result (32-bit libstdc++, C++11 ABI) is {char *p; size_t n;
// char local[16]}: p points at local for short text, else at memory from operator new (operator delete = free).
static void sf_call_feed(void *api, const char *json, char *out, size_t n) {
  if (sf_old_text) {
    void *text = NULL;
    sf.feed(&text, api, json);
    snprintf(out, n, "%s", text ? (const char *)text : "");
    if (text) sf_text_free(&text);
    return;
  }
  void *slot[6] = {0};
  sf.feed(slot, api, json);
  const char *s = slot[0];
  snprintf(out, n, "%s", s ? s : "");
  if (s && s != (const char *)slot + 8) free((void *)s);
}

enum { SF_ACB_FOREGROUND = 1, SF_PLAYSTATE_UNLOADED = 0, SF_PLAYSTATE_LOADED = 1, SF_PLAYSTATE_PLAYING = 2 };
static void sf_acb_cb(long id, long task, long ev, long app, long play, const char *reply) {
  if (sf_events_logged < 40) L("acb event %ld app %ld play %ld: %s", ev, app, play, reply ? reply : "-");
}
// Folder for logs, options and sockets: /tmp/<app id>. If someone created it as root (to write an options file), the
// app's user can't write there and run.sh would fail; then /tmp/<app id>.<uid> takes its place, with a copy of the
// options.
static char run_dir[600];
static int dir_ok(const char *d) {
  struct stat st;
  mkdir(d, 0700);
  return !lstat(d, &st) && S_ISDIR(st.st_mode) && !access(d, R_OK | W_OK | X_OK);
}
static int copy_small(const char *from,
                      const char *to) {  // 1 = copied; without a readable source there is no copy left
  char b[4096];
  size_t n = 0;
  unlink(to);
  FILE *f = fopen(from, "r");
  if (!f) return 0;
  n = fread(b, 1, sizeof b, f);
  fclose(f);
  FILE *o = fopen(to, "w");
  if (!o) return 0;
  int ok = fwrite(b, 1, n, o) == n;
  return !fclose(o) && ok;
}
static int pick_run_dir(void) {  // 1 = the second folder
  snprintf(run_dir, sizeof run_dir, "/tmp/%s", app_id);
  if (dir_ok(run_dir)) return 0;
  char d[600];
  snprintf(d, sizeof d, "/tmp/%s.%u", app_id, (unsigned)geteuid());
  if (!dir_ok(d)) return 0;
  static const char *const names[] = {"media.opts", "browser.flags"};
  for (int i = 0; i < 2; i++) {
    char a[700], b[700];
    snprintf(a, sizeof a, "%s/%s", run_dir, names[i]);
    snprintf(b, sizeof b, "%s/%s", d, names[i]);
    copy_small(a, b);
  }
  snprintf(run_dir, sizeof run_dir, "%s", d);
  return 1;
}

// LG's display service counts in the TV's menu layer: 1920x1080 on 4K TVs, 1280x720 on smaller models, where it then
// makes everything 1.5 times bigger ("before cal OSD" / "after cal OSD" in its log). run.sh asks for the layer's size
// (tv.model.osdResolution, width << 12 | height) in $T/osd.txt; a smaller one than 1920 means 1280x720.
static int osd_small(void) {
  static int v = -1;
  if (v < 0) {
    long n = 0;
    char path[600];
    snprintf(path, sizeof path, "%s/osd.txt", run_dir);
    FILE *f = fopen(path, "r");
    if (f) {
      if (fscanf(f, "%ld", &n) != 1) n = 0;
      fclose(f);
    }
    if (!n) return 0;  // not known yet: asked again at the next placing
    v = (n >> 12) > 0 && (n >> 12) < 1920;
    L("direct player: menu layer %ldx%ld%s", n >> 12, n & 4095, v ? ", places are given for 1280x720" : "");
  }
  return v;
}
static void sf_place(void) {
  if (sf_mode != SF_ACB || !sf_acb) return;
  int x = geom_x, y = geom_y, w = geom_w, h = geom_h;
  if (w <= 0 || h <= 0) {
    x = 0;
    y = 0;
    w = 1920;
    h = 1080;
  }
  long task = 0;
  // scrolled partly off the screen: ACB takes no negative place, so the visible part is cut out of the source
  int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > 1920 ? 1920 : x + w, y1 = y + h > 1080 ? 1080 : y + h;
  if ((x0 != x || y0 != y || x1 != x + w || y1 != y + h) && sf.acb_crop && src_w > 0 && src_h > 0) {
    int dw = x1 - x0, dh = y1 - y0;
    if (dw < 2 || dh < 2) return;  // nothing of it on the screen
    int sx = (int)((long long)(x0 - x) * src_w / w), sy = (int)((long long)(y0 - y) * src_h / h);
    int sw = (int)((long long)dw * src_w / w), sh = (int)((long long)dh * src_h / h);
    if (osd_small()) {
      x0 = x0 * 2 / 3;
      y0 = y0 * 2 / 3;
      dw = dw * 2 / 3;
      dh = dh * 2 / 3;
    }
    int c = sf.acb_crop(sf_acb, sx, sy, sw, sh, x0, y0, dw, dh, 0, &task);
    L("direct player: display window %d,%d %dx%d, source %d,%d %dx%d = %d", x0, y0, dw, dh, sx, sy, sw, sh, c);
    return;
  }
  int full = x == 0 && y == 0 && w >= 1920 && h >= 1080;
  if (!full && osd_small()) {
    x = x * 2 / 3;
    y = y * 2 / 3;
    w = w * 2 / 3;
    h = h * 2 / 3;
  }
  int r = sf.acb_window(sf_acb, x, y, w, h, full, &task);
  L("direct player: display window %d,%d %dx%d = %d", x, y, w, h, r);
}
// Player events (LG's thread). Event numbers: PF_EVENT_T in webosbrew/webos-userland StarfishMediaAPIs.h.
static void sf_event(int type, long long num, const char *str) {
  pthread_mutex_lock(&sf_mu);
  void *api = sf_api;
  long acb = sf_acb;
  pthread_mutex_unlock(&sf_mu);
  if (type != 0x0 && type != 0x2c && type != 0x2d && type != 0x2e && type != 0x26 && type != 0x27 && type != 0x31 &&
      sf_events_logged < 40) {
    sf_events_logged++;
    L("direct player: event 0x%x %lld %.200s", type, num, str ? str : "");
  }
  if (!api) return;
  vol_event(type);
  if (type == 0) hold_shown();
  long task = 0;
  switch (type) {
    case 0x31: {  // frames LG's player showed in the last 200 ms (Wren's notes: 4-5 at 24 fps): logged every 5 s
      static long long shown, ticks;
      shown += num;
      if (++ticks % 25 == 0) {
        L("direct player: %lld frames shown in 5 s (%.1f fps)", shown, shown / 5.0);
        shown = 0;
      }
      break;
    }
    case 0x16:  // load completed: the player is ready, start it
      if (acb) {
        sf.acb_sink(acb, 0);
        sf.acb_state(acb, SF_ACB_FOREGROUND, SF_PLAYSTATE_LOADED, &task);
      }
      if (!sf_ready) L("direct player: load completed, play = %d", sf.play(api));
      sf_ready = 1;
      if (acb && sf_fed > 0 && !sf_acb_playing) {
        sf_acb_playing = 1;
        L("direct player: ACB playing = %d", sf.acb_state(acb, SF_ACB_FOREGROUND, SF_PLAYSTATE_PLAYING, &task));
      }
      break;
    case 0x4:  // video info: ACB needs it to set up the picture
      if (acb && str) sf.acb_vdata(acb, str, NULL);
      break;
    case 0x7:  // audio info
      if (acb && str && sf.acb_adata) sf.acb_adata(acb, str, NULL);
      break;
    case 0x12:
    case 0x13:
      L("direct player: error %lld %.200s", num, str ? str : "");
      sf_err = 1;
      break;
  }
}

// The direct player's load message: BUFFERSTREAM with the stream's video codec, and PCM audio, or the compressed
// audio of es_cur (patch 0073: AAC with aacInfo, webOS 4 with media.opts esaudio=on).
static void sf_load_message(char *msg,
                            size_t n,
                            const struct cn_open *o,
                            const char *codec,
                            const char *window,
                            int audio) {
  int w = o->width > 1920 ? o->width : 1920, h = o->height > 1080 ? o->height : 1080;  // see smp_buffer_payload
  char win[160] = "", aud[48] = "", info[sizeof es_cur.info] = "";
  if (window && window[0]) snprintf(win, sizeof win, ",\"windowId\":\"%s\"", window);
  if (audio && es_cur.codec == 1) {
    snprintf(aud, sizeof aud, ",\"audio\":\"AAC\"");
    snprintf(info, sizeof info, "%s", es_cur.info);
  } else if (audio) {
    snprintf(aud, sizeof aud, ",\"audio\":\"PCM\"");
    snprintf(info, sizeof info,
             ",\"pcmInfo\":{\"channelMode\":\"stereo\",\"format\":\"S16LE\",\"sampleRate\":%.2f,"
             "\"bitsPerSample\":16,\"layout\":\"interleaved\"}",
             o->audio_rate / 1000.0);
  }
  snprintf(
      msg, n,
      "{\"args\":[{\"mediaTransportType\":\"BUFFERSTREAM\",\"option\":{\"appId\":\"%s\"%s,"
      "\"externalStreamingInfo\":{\"contents\":{\"codec\":{\"video\":\"%s\"%s},"
      "\"esInfo\":{\"pauseAtDecodeTime\":true,\"ptsToDecode\":%lld,\"seperatedPTS\":true},\"format\":\"RAW\","
      "\"provider\":\"Chrome\"%s},"
      "\"streamQualityInfo\":true,\"audioSync\":%s,\"streamQualityInfoCorruptedFrame\":true,"
      "\"streamQualityInfoNonFlushable\":true,"
      "\"restartStreaming\":false,\"bufferingCtrInfo\":{\"bufferMaxLevel\":0,\"bufferMinLevel\":0,\"preBufferByte\":0,"
      "\"qBufferLevelAudio\":0,\"qBufferLevelVideo\":0,\"srcBufferLevelAudio\":{\"minimum\":1,\"maximum\":1048576},"
      "\"srcBufferLevelVideo\":{\"minimum\":1,\"maximum\":8388608}}},"
      "\"needAudio\":false,\"queryPosition\":false,"
      "\"adaptiveStreaming\":{\"audioOnly\":false,\"maxWidth\":%d,\"maxHeight\":%d,\"maxFrameRate\":60}}}]}",
      app_id, win, codec, aud, start_ns(), info, audio ? "true" : "false", w, h);
}

// Opens a stream on the direct player. 0: it could not (the caller falls back to NDL).
static int sf_open(const struct cn_open *o, const char *window) {
  static const char *names[] = {NULL, "H264", "H265", "VP9", "AV1"};  // cn_open codec (patch 0023 NdlCodec)
  const char *codec = o->codec >= 1 && o->codec <= 4 ? names[o->codec] : NULL;
  if (!codec) {
    L("direct player: codec %d unknown", o->codec);
    return 0;
  }
  if (!sf_blocks[sf_next_block] && !(sf_blocks[sf_next_block] = calloc(1, 64 * 1024))) return 0;
  void *api = sf_blocks[sf_next_block];
  sf_next_block = (sf_next_block + 1) % 4;
  memset(api, 0, 64 * 1024);
  sf.ctor(api, NULL);
  long acb = 0;
  if (sf_mode == SF_ACB) {
    acb = sf.acb_create();
    if (!acb || !sf.acb_init(acb, 10 /* PLAYER_TYPE_MSE */, app_id, sf_acb_cb)) {
      L("direct player: ACB create/initialize failed (%ld)", acb);
      if (acb) sf.acb_destroy(acb);
      sf.dtor(api);
      return 0;
    }
  }
  sf_events_logged = 0;
  sf_feeds_logged = 0;
  sf_fed = 0;
  sf_ready = 0;
  sf_acb_playing = 0;
  sf_err = 0;
  sf_tries = 0;
  sf_placed = 0;
  sf_audio = o->audio_rate > 0 && !o_es_silent;
  pthread_mutex_lock(&sf_mu);
  sf_api = api;
  sf_acb = acb;
  pthread_mutex_unlock(&sf_mu);
  sf.fg(api);
  const char *mid = sf.media_id(api);
  if (acb) sf.acb_media_id(acb, mid ? mid : "");
  char msg[3072];
  sf_load_message(msg, sizeof msg, o, codec, window, sf_audio);
  L("direct player (%s): load %s", sf_mode == SF_ACB ? "ACB" : "window", msg);
  if (hv_state == HV_NEW) hv_note(HV_TRYING, "trying");
  CRUMB("StarfishMediaAPIs::Load (direct player)");
  _Bool r = sf.load(api, msg, sf_event);
  CRUMB(NULL);
  L("direct player: load = %d, media id %s", r, mid ? mid : "?");
  if (!r) {
    pthread_mutex_lock(&sf_mu);
    sf_api = NULL;
    sf_acb = 0;
    pthread_mutex_unlock(&sf_mu);
    if (acb) sf.acb_destroy(acb);
    sf.dtor(api);
    return 0;
  }
  if (sf_audio && es_cur.codec == 1) es_obj = api;
  hold_begin(api);
  sf_place();
  return 1;
}

// Feeds one access unit (video) or PCM block (audio); pts in ms since the stream's OPEN, the player wants ns.
static int sf_send(int video, const void *p, unsigned int n, long long pts_ms) {
  void *api = sf_api;
  if (!api || (!video && !sf_audio)) return 0;
  char json[160], res[128];
  snprintf(json, sizeof json, "{\"bufferAddr\":\"%p\",\"bufferSize\":%u,\"pts\":%lld,\"esData\":%d}", p, n,
           pts_ms * 1000000LL, video ? 1 : 2);
  sf_call_feed(api, json, res, sizeof res);
  if (strstr(res, "BufferFull")) return 1;
  int ok = strstr(res, "Ok") != NULL;
  if (sf_feeds_logged < 6 || (!ok && sf_feeds_logged < 30)) {
    sf_feeds_logged++;
    L("direct player: feed %s -> %s", json, res);
  }
  if (!video && es_obj == api) es_audio_feed("direct", json, res);
  if (!ok || !video) return 0;
  ++sf_fed;
  if (sf_acb && sf_ready && !sf_acb_playing) {
    sf_acb_playing = 1;
    long task = 0;
    int r = sf.acb_state(sf_acb, SF_ACB_FOREGROUND, SF_PLAYSTATE_PLAYING, &task);
    L("direct player: ACB playing = %d", r);
  }
  if (sf_fed == 1 || sf_fed % 1500 == 0)
    L("direct player: video frame %d pts %lld ms", sf_fed, pts_ms);
  return 0;
}

// Unload can take long and must not hold up the next stream: it runs on its own thread, and the caller waits at most 3
// s. End of stream only goes to a player that has finished loading: otherwise it ends the loading, and LG's pipeline
// thread is still in its AsyncDone handler when Unload frees the pipeline. Unload needs no EOS.
struct sf_gone {
  void *api;
  long acb;
  int fed, ready;
  volatile int done;
};
static void *sf_unload_thread(void *arg) {
  struct sf_gone *g = arg;
  if (g->fed && g->ready) sf.eos(g->api);
  _Bool r = sf.unload(g->api);
  sf.dtor(g->api);
  if (g->acb) {
    long task = 0;
    sf.acb_state(g->acb, SF_ACB_FOREGROUND, SF_PLAYSTATE_UNLOADED, &task);
    sf.acb_destroy(g->acb);
  }
  L("direct player: unload = %d after %d frames", r, g->fed);
  if (hv_state == HV_TRYING) hv_note(HV_NEW, NULL);
  g->done = 1;
  return NULL;
}
static void sf_close(const char *why) {
  pthread_mutex_lock(&sf_mu);
  void *api = sf_api;
  long acb = sf_acb;
  sf_api = NULL;
  sf_acb = 0;
  pthread_mutex_unlock(&sf_mu);
  if (!api) return;
  struct sf_gone *g = calloc(1, sizeof *g);  // freed by whoever finishes last; on a timeout it is kept (small)
  if (!g) return;
  g->api = api;
  g->acb = acb;
  g->fed = sf_fed;
  g->ready = sf_ready;
  L("direct player: close (%s)", why);
  pthread_t t;
  if (pthread_create(&t, NULL, sf_unload_thread, g)) {
    sf_unload_thread(g);
    free(g);
    return;
  }
  pthread_detach(t);
  for (int i = 0; i < 300 && !g->done; i++) usleep(10000);
  if (g->done)
    free(g);
  else
    L("direct player: unload still running after 3 s, going on");
}

static void feed_reset(void);
static void rate_result(int fd, struct cn_rate request, uint32_t applied) {
  struct {
    struct cn_hdr header;
    struct cn_rate body;
    int64_t applied_ms;
  } reply = {{CN_RATE_RESULT, sizeof request + sizeof(int64_t)}, request, 0};
  _Static_assert(sizeof reply == 48, "media rate reply");
  reply.body.applied = applied;
  reply.applied_ms = mono_ms();
  L("ndl control epoch=%u id=%u desired=%u applied=%u", request.epoch, request.id, request.desired, applied);
  send_msg(fd, &reply, sizeof reply);
}
static void rate_finish(uint32_t applied) {
  if (applied) playback_rate.applied = applied;
  if (cur_owner >= 0) rate_result(cur_owner, playback_rate.pending, applied);
  playback_rate.pending.id = 0;
}
static void rate_reset(void) {
  if (playback_rate.pending.id) rate_finish(0);
  memset(&playback_rate, 0, sizeof playback_rate);
  playback_rate.applied = 1000;
}
static void load_watch(void);
static int control_available(void) {
  if (!loaded || !smp_self || !smp_ready || live) return 0;
  pthread_mutex_lock(&hold_mu);
  int held = hold != HOLD_NO;
  pthread_mutex_unlock(&hold_mu);
  return !held;
}
static int peer_gone(int fd) {
  struct pollfd peer = {.fd = fd};
  return poll(&peer, 1, 0) > 0 && (peer.revents & (POLLHUP | POLLERR | POLLNVAL));
}
static int rate_available(void) {
  return playback_rate.hardware_rate && smp_setrate && !playback_rate.refill_paused && control_available();
}
static void rate_tick(void) {
  if (!playback_rate.pending.id) return;
  // A load error must report NOHW before stream_close cancels the rate request.
  load_watch();
  if (!playback_rate.pending.id) return;
  long long now = mono_ms();
  if (now < playback_rate.next) return;
  // If the event loop ran late, allow a ready player one first attempt
  // during the grace period. Retries have a separate, strict deadline.
  long long late = now - playback_rate.deadline;
  if (!rate_available() || peer_gone(cur_owner) || late >= (playback_rate.attempts ? 0 : 2000)) {
    rate_finish(0);
    return;
  }
  if (!smp_ready(smp_self)) {
    if (late >= 0)
      rate_finish(0);
    else
      playback_rate.next = now + 50;
    return;
  }
  uint32_t desired = playback_rate.pending.desired;
  char json[64];
  snprintf(json, sizeof json, "{\"playRate\":%u.%03u,\"audioOutput\":true}", desired / 1000, desired % 1000);
  if (!playback_rate.attempts) playback_rate.deadline = now + 500;
  if (smp_setrate(smp_self, json))
    rate_finish(desired);
  else if (++playback_rate.attempts >= 5)
    rate_finish(0);
  else
    playback_rate.next = now + 100;
}
// Pause only a loaded player. After a successful pause, allow Play even if
// readiness changed. Resume without reapplying the playback rate.
static void recover_message(int fd, struct cn_rate q) {
  if (!refill_enabled || !smp_pause || !smp_play || q.desired > 1 || !control_available()) {
    rate_result(fd, q, !q.desired);
    return;
  }
  int pause = !q.desired;
  if (pause != playback_rate.refill_paused &&
      (pause ? smp_ready(smp_self) && smp_pause(smp_self) : smp_play(smp_self))) {
    playback_rate.refill_paused = pause;
    if (!pause) feed_resume();
    playback_rate.prime_reports = 0;
  }
  rate_result(fd, q, !playback_rate.refill_paused);
}
static void rate_message(int fd, uint32_t type, const unsigned char *p, uint32_t len) {
  struct cn_rate q;
  if (len != sizeof q) {
    shutdown(fd, SHUT_RDWR);
    return;
  }
  memcpy(&q, p, sizeof q);
  load_watch();
  if (fd != cur_owner || !q.epoch || q.epoch != playback_rate.epoch || !q.id || q.applied ||
      memcmp(q.token, cur_token, sizeof q.token) || playback_rate.pending.id) {
    rate_result(fd, q, type == CN_RECOVER && !q.desired);
    return;
  }
  if (type == CN_RECOVER) {
    recover_message(fd, q);
    return;
  }
  if (q.desired < 250 || q.desired > 2000 || !rate_available()) {
    rate_result(fd, q, 0);
    return;
  }
  if (q.desired == playback_rate.applied) {
    rate_result(fd, q, playback_rate.applied);
    return;
  }
  playback_rate.pending = q;
  playback_rate.attempts = 0;
  playback_rate.next = mono_ms();
  playback_rate.deadline = playback_rate.next + 2000;
  rate_tick();
}

static void stream_close(const char *why) {
  feed_reset();
  rate_reset();
  hold_end();
  // compressed audio state belongs to the stream; NDL frees its player object at unload
  load_failed = 0;
  smp_self = NULL;
  es_obj = NULL;
  o_es_silent = 0;
  vol_reset();
  memset(&es_cur, 0, sizeof es_cur);
  hdr_cur[0] = 0;
  dovi_profile = 0;
  if (sf_api) {
    sf_close(why);
    loaded = 0;
    cur_owner = -1;
    memset(cur_token, 0, sizeof cur_token);
    return;
  }
  if (ndl_mode == 1) {
    if (old_aopen) {
      int r = ndl1_aclose();
      L("audio close (%s) = %d", why, r);
      old_aopen = 0;
    }
    if (old_vopen) {
      int r = ndl1_vclose();
      L("video close (%s) = %d", why, r);
      old_vopen = 0;
    }
    loaded = 0;
  } else if (loaded) {
    CRUMB("NDL_DirectMediaUnload");
    int r = ndl_unload();
    CRUMB(NULL);
    L("unload (%s) = %d", why, r);
    loaded = 0;
  }
  if (inited) {
    CRUMB("NDL_DirectMediaQuit");
    int r = ndl_quit();
    CRUMB(NULL);
    L("quit = %d", r);
    inited = 0;
  }
  cur_owner = -1;
  memset(cur_token, 0, sizeof cur_token);
}

static void stream_started(int fd, const struct cn_open *o) {
  vframes = 0;
  loaded = 1;
  cur_owner = fd;
  memcpy(cur_token, o->token, sizeof cur_token);
  src_w = o->width;
  src_h = o->height;
  feed_silence = !o->audio_rate || o_es_silent;
}

// API 1 (webOS 4). A failed call ends hardware video for the rest of the session: CN_NOHW (zero length) goes to the
// renderer, the stream is closed, and mark_bad sets old_hw_off and writes "bad" to $tdir/hw.state. Later OPENs get NOHW
// too.
static void old_fail(int fd, int mark_bad) {
  tell(fd, CN_NOHW);
  if (mark_bad) {
    old_hw_off = 1;
    FILE *f = fopen(hw_state, "w");
    if (f) {
      fputs("bad\n", f);
      fclose(f);
    }
  }
  const char *who = sf_guard && sf_mode != SF_OFF ? "direct player" : "old NDL API";
  L("%s: hardware video off for this session (%s)", who, hw_state);
  stream_close(who);
}
// webOS 3's direct player, once a second and after each message: places the picture again when the player is ready, and
// gives up when it reported an error or hasn't finished loading 8 s after the first of at least 15 frames.
static void sf_watch(void) {
  if (!sf_guard || !sf_api) return;
  if (sf_ready && !sf_placed) {
    sf_placed = 1;
    sf_place();
  }
  if (hv_state == HV_TRYING && sf_ready && !sf_err && sf_fed >= 100 && mono_ms() - sf_first_ms > 10000)
    hv_note(HV_OK, "ok");
  if (!sf_err && !sf_late()) return;
  L("direct player: %s, software video from now on in this session", sf_err ? "error" : "not loaded after 8 s");
  sf_bad = 1;
  if (hv_state == HV_TRYING) hv_note(HV_NEW, "failed");
  old_fail(cur_owner, 1);
}
static int old_play(int fd, int video, const void *p, unsigned int n, long long pts) {
  if (video) {
    vframes++;
    if (vframes == 1 || vframes % 1500 == 0) L("old NDL API: video frame %ld pts %lld ms", vframes, pts);
  }
  int r = video ? ndl1_vplay(p, n, (unsigned long long)pts) : ndl1_aplay((void *)p, n);
  if (!r) return 1;
  L("old NDL API: %s play = %d (%s)", video ? "video" : "audio", r, ndl_err());
  old_fail(fd, 1);
  return 0;
}
// Audio sample rate codes of API 1 (NDL_DIRECTAUDIO_SAMPLING_FREQ): 8k=2, 12k=4, 16k=5, 22.05k=6, 24k=7, 32k=8,
// 44.1k=9, 48k=10. Any other rate has no code and the old path refuses it. (API 2's table is different.)
static int api1_rate(int hz) {
  switch (hz) {
    case 8000: return 2;
    case 12000: return 4;
    case 16000: return 5;
    case 22050: return 6;
    case 24000: return 7;
    case 32000: return 8;
    case 44100: return 9;
    case 48000: return 10;
    default: return 0;
  }
}
static void old_video_cb(unsigned long long userdata) {}  // NDL calls it with the pts of each played frame; not used
// Opens video and audio with API 1 and places the picture with NDL_DirectVideoSetArea. There is no window id, no Load,
// and no pts: the renderer sends each frame at its own pts (patch 0023 Pump), so frames go in as they arrive.
static void stream_open_old(int fd, const struct cn_open *o) {
#define OLD_CHECK(what, call)                               \
  do {                                                      \
    int rc_ = (call);                                       \
    if (rc_) {                                              \
      L("old NDL API: %s = %d (%s)", what, rc_, ndl_err()); \
      old_fail(fd, 1);                                      \
      return;                                               \
    }                                                       \
  } while (0)
  if (o->codec != 1) {  // NDL_VIDEO_TYPE_H264 is the only codec API 1 takes; the renderer checks this too (patch 0039)
    L("old NDL API: codec %d refused, H.264 only", o->codec);
    old_fail(fd, 0);
    return;
  }
  int rate = o->audio_rate ? o->audio_rate : 48000;
  int af = api1_rate(rate);
  if (!af) {
    L("old NDL API: audio rate %d has no API 1 code", rate);
    old_fail(fd, 0);
    return;
  }
  OLD_CHECK("init", ndl1_init(app_id, NULL));
  inited = 1;
  NDL_DIRECTVIDEO_DATA_INFO_T vi = {o->width, o->height, 1};
  OLD_CHECK("video open", ndl1_vopen(&vi));
  old_vopen = 1;
  OLD_CHECK("video callback", ndl1_vcb(old_video_cb));
  int x = 0, y = 0, w = 1920, h = 1080;
  if (geom_w > 0 && geom_h > 0) {
    x = geom_x;
    y = geom_y;
    w = geom_w;
    h = geom_h;
  }
  OLD_CHECK("set area", ndl_setarea(x, y, w, h));
  NDL_DIRECTAUDIO_DATA_INFO_T ai;
  memset(&ai, 0, sizeof ai);
  ai.number_of_channel = 2;
  ai.bit_per_sample = 16;
  ai.no_delay_mode = 1;
  ai.no_delay_upper_time = 48;
  ai.no_delay_lower_time = 16;
  ai.channel = 0;
  ai.source = 1;
  ai.frequency = af;
  OLD_CHECK("audio open", ndl1_aopen(&ai));
  old_aopen = 1;
#undef OLD_CHECK
  L("old NDL API: open H.264 %dx%d audio=%d, area %d,%d %dx%d", o->width, o->height, o->audio_rate, x, y, w, h);
  stream_started(fd, o);
}
// Tells the browser which video has the decoder now, and its size: only that video's box moves the TV's picture
// (patch 0025).
static void tell_vsize(const struct cn_open *o) {
  struct {
    uint32_t type, len, width, height;
    uint64_t token[2];
  } m = {CN_VSIZE, 24, o->width, o->height, {0, 0}};
  memcpy(m.token, o->token, sizeof m.token);
  send_msg(winid_fd, &m, sizeof m);
}
static const char *video_window(void) {
  if (chrome_window_id[0]) return chrome_window_id;
  return wayland_up() ? window_id : NULL;
}
static void place_stream(const struct cn_open *o) {
  if (chrome_window_id[0] && winid_fd >= 0)
    tell_vsize(o);
  else
    place_video();
}
// Where each video's box is (GEOM on webOS 4), by its token (patch 0025): a page can hold several videos.
static struct cn_geom boxes[MAXC];
static int boxes_next;
static struct cn_geom *box_of(const void *token) {
  for (int i = 0; i < MAXC; i++)
    if (!memcmp(boxes[i].token, token, sizeof boxes[i].token)) return &boxes[i];
  return NULL;
}
// The current stream's video goes on in software.
static void refuse(int fd) { tell(fd, live ? CN_LOST : CN_NOHW); }
static void load_watch(void) {
  if (!load_failed) return;
  load_failed = 0;
  if (!loaded || sf_api || ndl_mode != 2) return;
  L("LG's player can't play this stream");
  refuse(cur_owner);
  stream_close("player error");
}
// Preambles can interleave on different sockets, even for the same video token.
// OpusHead is the only private audio data used by the formatter (up to 140 bytes).
struct stream_metadata {
  uint64_t hold_token[2];
  int hold_set;  // PLAY 0 before OPEN on this socket
  struct cn_audiocfg audio;
  unsigned char opus[140];
  struct cn_hdrcfg hdr;
  struct cn_dovicfg dovi;
};

static void capture_audio(struct stream_metadata *m, const unsigned char *p, uint32_t len) {
  struct cn_audiocfg *a = &m->audio;
  a->codec = 0;
  if (len < sizeof *a) return;
  memcpy(a, p, sizeof *a);
  if (a->codec != 2 || a->header_len > len - sizeof *a || a->header_len > sizeof m->opus)
    a->header_len = 0;
  if (a->header_len) memcpy(m->opus, p + sizeof *a, a->header_len);
}

static int set_hdr(const struct cn_hdrcfg *h) {
  if (!hdr_ok || !h->transfer) return 0;
  if (h->transfer != 16 && h->transfer != 18) {
    L("hdr: transfer %d is not PQ or HLG", h->transfer);
    return 0;
  }
  hdr_json(h, hdr_cur, sizeof hdr_cur);
  L("hdr: %s, primaries %d, matrix %d, %s range, mastering display %s, light levels %s",
    h->transfer == 16 ? "PQ" : "HLG", h->primaries, h->matrix, h->full_range ? "full" : "limited",
    h->has_mdcv ? "yes" : "no (typical values)", h->has_clli ? "yes" : "no");
  return 1;
}

// stream_close cleared the previous configuration. Apply only this OPEN's preamble.
static void load_metadata(const struct stream_metadata *m, const struct cn_open *o) {
  if (es_ok && o->audio_rate && m->audio.codec && !memcmp(m->audio.token, o->token, sizeof o->token))
    es_audiocfg(&m->audio, m->opus);
  if (!memcmp(m->hdr.token, o->token, sizeof o->token)) set_hdr(&m->hdr);
  if (hdr_ok && m->dovi.profile && !memcmp(m->dovi.token, o->token, sizeof o->token)) {
    int profile = m->dovi.profile;
    if (profile == 5 || profile == 8) dovi_profile = profile;
    L("dolby vision: profile %d%s", profile, dovi_profile ? "" : " not passed on");
  }
}

static void stream_open(int fd,
                        const struct cn_open *o,
                        const struct stream_metadata *metadata,
                        uint32_t epoch,
                        uint32_t flags) {
  if (live_cfg.busy && !memcmp(live_cfg.token, o->token, sizeof o->token)) return;  // patch 0108: refused
  lost_remove(fd);
  closed_fd = -1;
  if (cur_owner >= 0 && cur_owner != fd) {  // another video takes the decoder (patches 0108 and 0099)
    tell(cur_owner, CN_LOST);
    if (!live) lost_add(cur_owner);
  }
  lost_tell(CN_BUSY);
  stream_close("reopen");
  playback_rate.epoch = epoch;
  playback_rate.hardware_rate = rate_enabled && epoch && (flags & 1);
  cur_playing = cur_played = 0;
  if (!ndl_ok) return;
  live = live_cfg.set && !memcmp(live_cfg.token, o->token, sizeof o->token);
  live_cfg.set = 0;
  const struct cn_geom *box = box_of(o->token);
  if (box) {
    geom_x = box->x;
    geom_y = box->y;
    geom_w = box->w;
    geom_h = box->h;
  }
  live_t0 = live_pts = 0;
  vfeed_ms = mono_ms();
  start_ms = o->start_ms > 0 ? o->start_ms : 0;
  start_sub = start_mode ? 0 : start_ms;
  if (start_ms) L("stream starts at %lld ms", start_ms);
  if (smp_pause && smp_play && metadata->hold_set && !memcmp(metadata->hold_token, o->token, sizeof o->token)) {
    pthread_mutex_lock(&hold_mu);
    hold = HOLD_WAIT;
    pthread_mutex_unlock(&hold_mu);
  }
  load_metadata(metadata, o);
  es_afeeds = 0;
  es_vol = 100;  // the renderer sends VOLUME right after its OPEN
  vol_reset();
  if (es_cur.codec && !(es_codecs & 1 << es_cur.codec)) {
    // a codec this launcher didn't offer (the renderer reads the same CN_MEDIA_ES_AUDIO, so it shouldn't happen):
    // LG's player would get compressed bytes as PCM. Play the stream without sound instead.
    L("compressed audio: codec %d not offered here, stream plays without sound", es_cur.codec);
    memset(&es_cur, 0, sizeof es_cur);
    o_es_silent = 1;
  }
  if (sf_mode != SF_OFF && !sf_bad) {
    const char *wid = sf_mode == SF_WINDOW ? video_window() : NULL;
    if (sf_mode == SF_WINDOW && !wid) {
      refuse(fd);
      return;
    }
    src_w = o->width;
    src_h = o->height;  // sf_open places the picture (sf_place)
    if (sf_open(o, wid)) {
      stream_started(fd, o);
      if (sf_mode == SF_WINDOW) place_stream(o);
      return;
    }
    sf_bad = 1;
    if (sf_guard) {
      if (hv_state == HV_TRYING) hv_note(HV_NEW, "failed");
      old_fail(fd, 1);
      return;
    }
    L("direct player failed: NDL from now on in this session");
  }
  if (ndl_mode == 1 && old_hw_off) {  // hardware video is off: the renderer decodes in software
    tell(fd, CN_NOHW);
    return;
  }
  if (ndl_mode == 1) {
    // NDL API 1 takes PCM only: compressed audio from the renderer is dropped and silence fed (as for a stream
    // without audio). Only when the direct player failed with esaudio=on.
    if (es_cur.codec) {
      L("compressed audio: the direct player failed, NDL API 1 plays this stream without sound");
      o_es_silent = 1;
    }
    stream_open_old(fd, o);
    return;
  }
  const char *wid = video_window();
  if (!wid) {
    refuse(fd);
    return;
  }
  CRUMB("NDL_DirectMediaSetWindowId");
  int r = ndl_setwin(wid);
  CRUMB("NDL_DirectMediaInit");
  int r2 = ndl_init(app_id);
  CRUMB(NULL);
  if (r2) {
    L("init = %d (%s)", r2, ndl_err());
    refuse(fd);
    return;
  }
  inited = 1;
  NDL_DATA_INFO info;
  memset(&info, 0, sizeof info);
  info.video.type = o->codec;
  info.video.width = o->width;
  info.video.height = o->height;
  static const int rates[][2] = {{48000, 1}, {44100, 2}, {32000, 3}, {24000, 4},
                                 {16000, 5}, {12000, 6}, {8000, 7},  {22050, 8}};
  int rate = o->audio_rate ? o->audio_rate : 48000;
  if (!live) {
    info.audio.pcm.type = 1;
    info.audio.pcm.format = "S16LE";
    info.audio.pcm.layout = "interleaved";
    info.audio.pcm.channelMode = "stereo";
    info.audio.pcm.sampleRate = 1;
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; i++) {
      if (rates[i][0] == rate) info.audio.pcm.sampleRate = rates[i][1];
    }
  }  // live video: no audio stream (type 0)
  CRUMB("NDL_DirectMediaLoad");
  int r3 = ndl_load(&info, load_cb);
  CRUMB(NULL);
  if (es_cur.codec && !r3 && !es_obj) {
    // NDL kept its game player (PCM only): drop the compressed audio and feed silence, as for a stream without audio
    L("compressed audio: the load stayed on NDL's game player, stream plays without sound");
    o_es_silent = 1;
  }
  L("open codec=%d %dx%d audio=%d: setwindow=%d init=%d load=%d (%s)", o->codec, o->width, o->height, o->audio_rate, r,
    r2, r3, r3 ? ndl_err() : "");
  if (r3) {
    refuse(fd);
    stream_close("load failed");
    return;
  }
  stream_started(fd, o);
  if (live) tell(fd, CN_LIVE);
  place_stream(o);
}

static int vfails, afails;
// Only the socket thread owns these queues. Keep packet bytes, never the
// caller's read buffer or the transient bufferAddr in Starfish's JSON.
struct feed_packet {
  struct feed_packet *next;
  long long pts;
  unsigned size;
  unsigned char data[];
};
struct feed_lane {
  struct feed_packet *head, *tail;
  long long next_try, blocked_since;
  size_t drained;
};
static struct feed_lane lanes[2];  // audio, video
static size_t feed_bytes, feed_count;

// Account for pauses even when the event loop did not run during the pause.
static void feed_resume(void) {
  for (int i = 0; i < 2; i++)
    if (lanes[i].head) lanes[i].next_try = lanes[i].blocked_since = mono_ms();
}

static void feed_pop(struct feed_lane *q) {
  struct feed_packet *p = q->head;
  q->head = p->next;
  if (!q->head) q->tail = NULL;
  feed_bytes -= p->size;
  --feed_count;
  free(p);
}
static void feed_reset(void) {
  if (lanes[0].drained || lanes[1].drained || feed_count)
    L("feed retry: audio=%zu video=%zu discarded=%zu", lanes[0].drained, lanes[1].drained, feed_count);
  lanes[0].drained = lanes[1].drained = 0;
  for (int i = 0; i < 2; i++)
    while (lanes[i].head) feed_pop(&lanes[i]);
}

// Only report the first accepted packet or backpressure per track per
// pause. Replies use the same ordered socket and CLOSE boundary as PLAY.
static void prime_report(int video, int full) {
  if (!playback_rate.refill_paused) return;
  unsigned type = full ? (video ? CN_VIDEO_FULL : CN_AUDIO_FULL)
                       : (video ? CN_VIDEO_FED : CN_AUDIO_FED);
  unsigned bit = 1u << (type - CN_VIDEO_FED);
  if (!(playback_rate.prime_reports & bit)) {
    playback_rate.prime_reports |= bit;
    tell(cur_owner, type);
  }
}

static int feed_full(int video, void *data, unsigned size, long long pts) {
  if (sf_api) return sf_send(video, data, size, pts);
  ndl_feed_result = FEED_UNKNOWN;
  int r = video ? ndl_vplay(data, size, pts) : ndl_aplay(data, size, pts);
  if (ndl_feed_result == FEED_FULL) return 1;
  if (ndl_feed_result == FEED_OK) prime_report(video, 0);
  if (r && (video ? vfails++ : afails++) < 10)
    L("%s play = %d (%s)", video ? "video" : "audio", r, ndl_err());
  if (r && live) tell(cur_owner, CN_KEY);
  if (video && (++vframes == 1 || vframes % 1500 == 0 || (live && vframes % 300 == 0))) {
    int bl = -1;
    if (ndl_vbuflen) ndl_vbuflen(&bl);
    L("video frame %ld pts %lld size %u, render buffer %d", vframes, pts, size, bl);
  }
  return 0;
}

static void feed_stall(void) {
  L("feed stalled: %zu packets, %zu bytes", feed_count, feed_bytes);
  tell(cur_owner, CN_FEED_STALL);
  closed_fd = cur_owner;
  stream_close("feed stalled");
}

static void feed_submit(int video, void *data, unsigned size, long long pts) {
  struct feed_lane *q = &lanes[video];
  if (sf_api && video && !sf_tries++) sf_first_ms = mono_ms();
  if (!q->head && !feed_full(video, data, size, pts)) return;
  // Bound both payload and list overhead, including tiny audio packets.
  if (size > (16u << 20) - feed_bytes || feed_count >= 512) {
    feed_stall();
    return;
  }
  struct feed_packet *p = malloc(sizeof *p + size);
  if (!p) {
    feed_stall();
    return;
  }
  p->next = NULL;
  p->pts = pts;
  p->size = size;
  memcpy(p->data, data, size);
  if (q->tail) {
    q->tail->next = p;
  } else {
    q->head = p;
    q->blocked_since = mono_ms();
    q->next_try = q->blocked_since + 5;
  }
  q->tail = p;
  feed_bytes += size;
  ++feed_count;
  prime_report(video, 1);
}

static int media_wait(int timeout) {
  if (!feed_count && !playback_rate.pending.id) return timeout;
  long long now = mono_ms(), wake = now + timeout;
  if (playback_rate.pending.id && playback_rate.next < wake) wake = playback_rate.next;
  for (int i = 0; i < 2; i++)
    if (lanes[i].head && lanes[i].next_try < wake) wake = lanes[i].next_try;
  return wake > now ? (int)(wake - now) : 0;
}

// Service control messages first. Drain a bounded batch per track so a
// full video queue cannot block audio, CLOSE, rate changes or Wayland.
static void feed_tick(void) {
  if (!feed_count) return;
  for (int i = 0; i < 2; i++) {
    struct feed_lane *q = &lanes[i];
    if (!q->head || mono_ms() < q->next_try) continue;
    for (int n = 0; q->head && n < 8; n++) {
      struct feed_packet *p = q->head;
      if (feed_full(i, p->data, p->size, p->pts)) {
        long long now = mono_ms();
        int paused = !cur_playing || playback_rate.refill_paused;
        // Let the webOS 3 load watchdog decide whether hardware is available.
        int loading = sf_api && sf_guard && !sf_ready;
        if (!paused && (loading ? now - q->blocked_since > SF_LOAD_TIMEOUT_MS
                                : now - q->blocked_since >= 2000)) {
          feed_stall();
          return;
        }
        q->next_try = now + (paused ? 50 : 5);
        break;
      }
      ++q->drained;
      feed_pop(q);
      q->blocked_since = mono_ms();
    }
  }
}

static void on_msg(int fd, uint32_t type, unsigned char *p, uint32_t len, struct stream_metadata *m) {
  static int16_t silence[1600 * 2];
  switch (type) {
    case CN_OPEN:
      // copied out first: messages sit at any offset in the read buffer, and the compiler may load cn_open's 8-byte
      // fields with LDRD, which faults (SIGBUS) on an address that isn't 4-byte aligned
      if (len >= sizeof(struct cn_open)) {
        struct cn_open o;
        memcpy(&o, p, sizeof o);
        uint32_t epoch = 0, flags = 0;
        const unsigned char *extension = p + sizeof o;
        if (rate_enabled && len == sizeof o + sizeof epoch) {
          memcpy(&epoch, extension, sizeof epoch);
          flags = 1;  // Original rate-only OPEN.
        } else if ((rate_enabled || refill_enabled) && len == sizeof o + sizeof epoch + sizeof flags) {
          memcpy(&epoch, extension, sizeof epoch);
          memcpy(&flags, extension + sizeof epoch, sizeof flags);
        }
        stream_open(fd, &o, m, epoch, flags);
      }
      break;
    case CN_VIDEO:
    case CN_AUDIO: {
      if (!loaded || fd != cur_owner || len < 8) break;
      if (type == CN_VIDEO) vfeed_ms = mono_ms();
      long long pts;
      memcpy(&pts, p, 8);
      // Sound well before the start is never heard, but LG's player keeps it until the picture is there: more than its
      // 1 MB (5.5 s of PCM) filled the queue and the frames behind it never got in.
      int before = start_mode == 1 && !start_sub && pts + 200 < start_ms;
      if (type == CN_AUDIO && before) break;
      static long hidden;
      static double hidden_t;
      if (type == CN_VIDEO && start_ms) {  // one line per seek: how many frames the player decodes without showing them
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        double t = ts.tv_sec + ts.tv_nsec / 1e9;
        if (!hidden++) hidden_t = t;
        if (pts >= start_ms) {
          L("start reached: %ld frames before it, sent in %.0f ms", hidden - 1, (t - hidden_t) * 1000);
          hidden = 0;
          start_ms = 0;
        }
      } else if (type == CN_VIDEO)
        hidden = 0;
      pts = pts > start_sub ? pts - start_sub : 0;
      if (type == CN_AUDIO && o_es_silent) break;  // compressed audio this stream's player can't take
      if (!sf_api && ndl_mode == 1) {  // API 1: no pts, and a failed call ends the session's hardware video (old_fail)
        if (old_play(fd, type == CN_VIDEO, p + 8, len - 8, pts) && type == CN_VIDEO && feed_silence)
          old_play(fd, 0, silence, sizeof silence, pts);
        break;
      }
      if (!sf_api && live && type == CN_VIDEO) {  // shown on arrival: time counts from the first frame, always forward
        if (!live_t0) live_t0 = vfeed_ms;
        live_pts = pts = vfeed_ms - live_t0 > live_pts ? vfeed_ms - live_t0 : live_pts + (vframes > 0);
      }
      feed_submit(type == CN_VIDEO, p + 8, len - 8, pts);
      if (sf_api) sf_watch();
      else if (loaded && type == CN_VIDEO && !live && feed_silence && !before)
        feed_submit(0, silence, sizeof silence, pts);
      break;
    }
    case CN_WINID:
      if (len > 0 && len < sizeof chrome_window_id) {
        memcpy(chrome_window_id, p, len);
        chrome_window_id[len] = 0;
        winid_fd = fd;
        L("browser exported video window %s", chrome_window_id);
      }
      break;
    case CN_CLOSE:
      if (len >= 16 && fd == cur_owner && !memcmp(p, cur_token, 16)) {
        stream_close("close");
        closed_fd = fd;
      }  // a seek, or the end (client_drop)
      if (len == 16 + sizeof(uint32_t)) {
        // Order old ownership notifications before the next ASK or OPEN.
        lost_remove(fd);
        tell(fd, CN_CLOSE);
      }
      break;
    case CN_SRC: {
      struct {
        uint64_t token[2];
        int32_t w, h;
      } s;
      if (len < sizeof s || !loaded || fd != cur_owner || memcmp(p, cur_token, sizeof cur_token)) break;
      memcpy(&s, p, sizeof s);
      src_w = s.w;
      src_h = s.h;
      if (sf_mode == SF_ACB) sf_place();
      break;
    }
    case CN_LIVE: live_message(fd, p, len); break;
    case CN_ASK: ask_message(fd, p, len); break;
    case CN_STATE: state_message(fd, p, len); break;
    case CN_AUDIOCFG: capture_audio(m, p, len); break;
    case CN_HDR:
      m->hdr.transfer = 0;
      if (len >= sizeof m->hdr) memcpy(&m->hdr, p, sizeof m->hdr);
      if (fd == cur_owner && loaded && smp_self && !memcmp(m->hdr.token, cur_token, sizeof cur_token) &&
          set_hdr(&m->hdr))
        hdr_apply(smp_self, "change");
      break;
    case CN_DOVI:
      m->dovi.profile = 0;
      if (len >= sizeof m->dovi) memcpy(&m->dovi, p, sizeof m->dovi);
      break;
    case CN_PLAY_RATE:
    case CN_RECOVER: rate_message(fd, type, p, len); break;
    case CN_PLAY: {
      int32_t on;
      if (len < 20) break;
      memcpy(&on, p + 16, sizeof on);
      if (!on) {
        memcpy(m->hold_token, p, sizeof m->hold_token);
        m->hold_set = 1;
        break;
      }
      m->hold_set = 0;
      if (loaded && fd == cur_owner && !memcmp(p, cur_token, 16)) hold_release();
      break;
    }
    case CN_VOLUME: {
      float v;
      if (len < 20 || !loaded || fd != cur_owner || memcmp(p, cur_token, 16)) break;
      memcpy(&v, p + 16, sizeof v);
      int nv = !(v > 0) ? 0 : v >= 1 ? 100 : (int)(v * 100 + 0.5f);  // NaN counts as 0
      int changed = nv != es_vol;
      es_vol = nv;
      if (changed || es_afeeds == 0) es_apply_volume("page");
      break;
    }
    case CN_GEOM: {
      if (len < sizeof(struct cn_geom)) break;
      struct cn_geom gm;
      memcpy(&gm, p, sizeof gm);
      const struct cn_geom *g = &gm;     // aligned copy, as for OPEN
      if (g->token[0] || g->token[1]) {  // one video's box: kept, and used now if it is the one playing (patch 0025)
        struct cn_geom *b = box_of(g->token);
        if (!b) b = &boxes[boxes_next++ % MAXC];
        *b = gm;
        if (loaded && memcmp(g->token, cur_token, sizeof cur_token)) break;
      }
      if (g->x != geom_x || g->y != geom_y || g->w != geom_w || g->h != geom_h) {
        geom_x = g->x;
        geom_y = g->y;
        geom_w = g->w;
        geom_h = g->h;
        if (loaded && sf_api && sf_mode == SF_ACB)
          sf_place();
        else if (loaded && !chrome_window_id[0])
          place_video();
        if (loaded && !sf_api && ndl_mode == 1 && ndl_setarea) {
          int r = ndl_setarea(geom_x, geom_y, geom_w, geom_h);
          L("set area %d,%d %dx%d = %d", geom_x, geom_y, geom_w, geom_h, r);
        }
      }
      break;
    }
  }
}

// ---- clients ----
static struct client {
  int fd;
  unsigned char *buf;
  size_t n, cap;
  struct stream_metadata metadata;
} cl[MAXC];
static void client_drop(struct client *c) {
  lost_remove(c->fd);
  if (c->fd == cur_owner) {
    stream_close("client gone");
    closed_fd = c->fd;
  }
  if (c->fd == closed_fd) {
    closed_fd = -1;
    lost_tell(CN_FREE);
  }
  if (c->fd == winid_fd) {
    winid_fd = -1;
    chrome_window_id[0] = 0;
  }
  close(c->fd);
  free(c->buf);
  memset(c, 0, sizeof *c);
  c->fd = -1;
}
static void client_read(struct client *c) {
  // One bounded read per poll turn so a busy sender cannot starve the
  // other clients or the decoder retries. Retain any partial message.
  const size_t chunk = 65536;
  if (c->cap - c->n < chunk) {
    size_t nc = c->cap ? c->cap * 2 : 262144;
    unsigned char *nb = realloc(c->buf, nc);
    if (!nb) {
      client_drop(c);
      return;
    }
    c->buf = nb;
    c->cap = nc;
  }
  ssize_t r = read(c->fd, c->buf + c->n, chunk);
  if (r == 0) {
    client_drop(c);
    return;
  }
  if (r < 0) {
    if (errno != EINTR && errno != EAGAIN) client_drop(c);
    return;
  }
  c->n += r;
  size_t off = 0;
  while (c->n - off >= sizeof(struct cn_hdr)) {
    struct cn_hdr h;
    memcpy(&h, c->buf + off, sizeof h);
    if (h.len > 64 << 20) {
      L("bad message len %u", h.len);
      client_drop(c);
      return;
    }
    if (c->n - off - sizeof h < h.len) break;
    on_msg(c->fd, h.type, c->buf + off + sizeof h, h.len, &c->metadata);
    if (h.type == CN_OPEN || h.type == CN_CLOSE || h.type == CN_VIDEO || h.type == CN_AUDIO) {
      c->metadata.hold_set = 0;
      c->metadata.audio.codec = 0;
      c->metadata.hdr.transfer = 0;
      c->metadata.dovi.profile = 0;
    }
    off += sizeof h + h.len;
  }
  memmove(c->buf, c->buf + off, c->n - off);
  c->n -= off;
}

// ---- TV too old? ----
// The browser needs glibc 2.24 (webOS 4.4), or 2.19 (webOS 3.4) with the libraries in lib/old-tv; bin/requires says
// which. On an older TV the loader refuses browser/chrome without a word. This launcher is built against glibc 2.17
// (build.sh, zig), so it starts there too and tells the user.
#define CN_GLIBC_MAJOR 2
#define CN_GLIBC_MINOR 24

static void webos_version(char *out, size_t n) {
  out[0] = 0;
  char buf[4096];
  FILE *f = fopen("/var/run/nyx/os_info.json", "r");
  if (f) {
    size_t r = fread(buf, 1, sizeof buf - 1, f);
    buf[r] = 0;
    fclose(f);
    char *k = strstr(buf, "\"webos_release\"");
    if (k && (k = strchr(k + 15, '"'))) {
      k++;
      size_t i = 0;
      while (k[i] && k[i] != '"' && i + 1 < n) {
        out[i] = k[i];
        i++;
      }
      out[i] = 0;
    }
  }
}

static void toast(const char *msg) {
  char json[1024];
  snprintf(json, sizeof json, "{\"sourceId\":\"%s\",\"message\":\"%s\"}", app_id, msg);
  static const char *tools[] = {"/usr/bin/luna-send-pub", "/usr/bin/luna-send", "/bin/luna-send-pub", "/bin/luna-send"};
  for (unsigned i = 0; i < sizeof tools / sizeof *tools; i++) {
    if (access(tools[i], X_OK)) continue;
    pid_t p = fork();
    if (p == 0) {
      int nul = open("/dev/null", O_RDWR);
      if (nul >= 0) {
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
      }
      execl(tools[i], tools[i], "-n", "1", "luna://com.webos.notification/createToast", json, (char *)NULL);
      _exit(127);
    }
    int st = 0;
    if (p > 0 && waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
      L("toast sent with %s", tools[i]);
      return;
    }
    L("toast with %s failed (status %d)", tools[i], st);
  }
}

// 1 if this TV can't run the browser (and the user was told), 0 if it can.
// <app>/bin/requires (written by mkipk.py) overrides the defaults: lines "glibc=2.19" and "webos=webOS 3.4".
static int tv_too_old(const char *bin) {
  int need_maj = CN_GLIBC_MAJOR, need_min = CN_GLIBC_MINOR;
  char need_webos[64] = "webOS 4.4";
  char rp[700];
  snprintf(rp, sizeof rp, "%s/requires", bin);
  FILE *rf = fopen(rp, "r");
  if (rf) {
    char line[128];
    while (fgets(line, sizeof line, rf)) {
      line[strcspn(line, "\r\n")] = 0;
      if (!strncmp(line, "glibc=", 6))
        sscanf(line + 6, "%d.%d", &need_maj, &need_min);
      else if (!strncmp(line, "webos=", 6))
        snprintf(need_webos, sizeof need_webos, "%s", line + 6);
    }
    fclose(rf);
  }
  const char *g = gnu_get_libc_version();
  int maj = 0, min = 0;
  sscanf(g, "%d.%d", &maj, &min);
  char wv[64];
  webos_version(wv, sizeof wv);
  L("compat: glibc %s (needs %d.%d), webOS %s", g, need_maj, need_min, wv[0] ? wv : "?");
  // before webOS 4.4: run.sh then takes the four libraries in lib/old-tv, which those TVs lack or have too old
  if (maj == 2 && min < CN_GLIBC_MINOR)
    setenv("CN_OLD_TV", "1", 1);
  else
    unsetenv("CN_OLD_TV");
  if ((maj > need_maj || (maj == need_maj && min >= need_min))) return 0;
  char msg[300];
  snprintf(msg, sizeof msg, "Chromium needs %s or newer. This TV has webOS %s.", need_webos,
           wv[0] ? wv : "an older version");
  toast(msg);
  return 1;
}

// ---- can Chrome's GPU path start on this TV? ----
// Detect older drivers (including EGL 1.4 Mali) that need the extra window and draw probe.
// Check the TV library in a child so the long-lived launcher does not load the driver.
// Exit 0 for eglGetPlatformDisplay, 1 if absent, 2 if libEGL.so.1 is missing.
static int egl_platform_display_check(void) {
  pid_t p = fork();
  if (p == 0) {
    void *h = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) _exit(2);
    void *f = dlsym(h, "eglGetPlatformDisplay");
    if (!f) {
      void *(*gpa)(const char *);
      *(void **)&gpa = dlsym(h, "eglGetProcAddress");
      if (gpa) f = gpa("eglGetPlatformDisplay");
    }
    _exit(f ? 0 : 1);
  }
  int st = 0;
  if (p < 0 || waitpid(p, &st, 0) != p) return -1;
  return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}

// ---- GPU probe ----
// Asks the TV's own EGL/GLES driver what it offers: entry points, client
// extensions, every way of opening a display (eglGetPlatformDisplay, ...EXT, eglGetDisplay on our wl_display and on
// EGL_DEFAULT_DISPLAY) with its eglInitialize result and error, EGL version/vendor/extensions, configs, the GL
// renderer of a test context, a 1-pixel draw into a pbuffer, and creating (not showing) a Wayland window surface.
// Every line goes to media.log as "gpuprobe: ...". It runs in a child with a time limit, logging each step before
// doing it, so the log shows where a driver hangs.
// Nothing is committed to the compositor, so no window appears.
// Runs: once per boot on TVs where the check above turns the GPU off, and on every start with media.opts
// "gpuprobe"; "nogpuprobe" turns it off. Cost: ~0.1-0.5 s at that start, at most the time limit.
#define GP(fmt, ...) L("gpuprobe: " fmt, ##__VA_ARGS__)
enum {
  E_SUCCESS = 0x3000,
  E_BUFFER_SIZE = 0x3020,
  E_ALPHA = 0x3021,
  E_BLUE = 0x3022,
  E_GREEN = 0x3023,
  E_RED = 0x3024,
  E_DEPTH = 0x3025,
  E_STENCIL = 0x3026,
  E_CONFIG_ID = 0x3028,
  E_SAMPLES = 0x3031,
  E_SURFACE_TYPE = 0x3033,
  E_NONE = 0x3038,
  E_RENDERABLE = 0x3040,
  E_VENDOR = 0x3053,
  E_VERSION = 0x3054,
  E_EXTENSIONS = 0x3055,
  E_HEIGHT = 0x3056,
  E_WIDTH = 0x3057,
  E_CLIENT_APIS = 0x308D,
  E_CONTEXT_CLIENT_VERSION = 0x3098,
  E_OPENGL_ES_API = 0x30A0,
  E_PLATFORM_WAYLAND = 0x31D8,
  E_PBUFFER_BIT = 1,
  E_WINDOW_BIT = 4,
  E_ES2_BIT = 4,
  G_VENDOR = 0x1F00,
  G_RENDERER = 0x1F01,
  G_VERSION = 0x1F02,
  G_EXTENSIONS = 0x1F03,
  G_SL_VERSION = 0x8B8C,
  G_COLOR_BUFFER_BIT = 0x4000,
  G_RGBA = 0x1908,
  G_UNSIGNED_BYTE = 0x1401,
};
static void gp_file(const char *path) {
  char b[256];
  FILE *f = fopen(path, "r");
  if (!f) return;
  if (fgets(b, sizeof b, f)) {
    b[strcspn(b, "\r\n")] = 0;
    GP("%s: %s", path, b);
  }
  fclose(f);
}
static int gl_checks(void *(*gpa)(const char *), const char *where) {
  void *gh = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
#define GF(v, n)                             \
  do {                                       \
    *(void **)&v = gh ? dlsym(gh, n) : NULL; \
    if (!v && gpa) *(void **)&v = gpa(n);    \
  } while (0)
  const unsigned char *(*gl_string)(unsigned);
  void (*gl_clear_color)(float, float, float, float), (*gl_clear)(unsigned);
  void (*gl_read)(int, int, int, int, unsigned, unsigned, void *), (*gl_finish)(void);
  GF(gl_string, "glGetString");
  GF(gl_clear_color, "glClearColor");
  GF(gl_clear, "glClear");
  GF(gl_read, "glReadPixels");
  GF(gl_finish, "glFinish");
#undef GF
  if (gl_string) {
    const unsigned char *g;
    g = gl_string(G_VENDOR);
    GP("GL vendor: %s", g ? (const char *)g : "?");
    g = gl_string(G_RENDERER);
    GP("GL renderer: %s", g ? (const char *)g : "?");
    g = gl_string(G_VERSION);
    GP("GL version: %s", g ? (const char *)g : "?");
    g = gl_string(G_SL_VERSION);
    GP("GLSL version: %s", g ? (const char *)g : "?");
    g = gl_string(G_EXTENSIONS);
    GP("GL extensions: %s", g ? (const char *)g : "?");
  }
  if (gl_clear_color && gl_clear && gl_read && gl_finish) {
    unsigned char px[4] = {0};
    GP("drawing into the %s", where);
    gl_clear_color(1.0f, 0.0f, 0.0f, 1.0f);
    gl_clear(G_COLOR_BUFFER_BIT);
    gl_finish();
    gl_read(0, 0, 1, 1, G_RGBA, G_UNSIGNED_BYTE, px);
    GP("%s draw: pixel %02x%02x%02x%02x (%s)", where, px[0], px[1], px[2], px[3],
       px[0] == 0xff && px[1] == 0 && px[2] == 0 ? "OK, the GPU draws" : "WRONG");
    return px[0] == 0xff && px[1] == 0 && px[2] == 0;
  }
  return 0;
}
// Software video: the browser wraps each plane of a picture (one component per pixel) into an EGL image. PowerVR
// drivers refuse that (Chromium's driver list has it for Android, entry 180), and the video stays white with sound
// (webOS 3.4, issue #56). 0: the driver takes them; 1: it refuses, or this cannot tell (the browser then goes without,
// which works everywhere). Needs a current context.
static int refuses_plane_images(void *(*gpa)(const char *), void *dpy, void *ctx, int (*get_error)(void)) {
  void *gh = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
  void (*gen)(int, unsigned *), (*bind)(unsigned, unsigned), (*del)(int, const unsigned *), (*finish)(void);
  void (*image)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
  unsigned (*gl_error)(void);
  void *(*create)(void *, void *, unsigned, void *, const int *);
  unsigned (*destroy)(void *, void *);
#define GF(v, n)                             \
  do {                                       \
    *(void **)&v = gh ? dlsym(gh, n) : NULL; \
    if (!v && gpa) *(void **)&v = gpa(n);    \
  } while (0)
  GF(gen, "glGenTextures");
  GF(bind, "glBindTexture");
  GF(del, "glDeleteTextures");
  GF(image, "glTexImage2D");
  GF(gl_error, "glGetError");
  GF(finish, "glFinish");
  GF(create, "eglCreateImageKHR");
  GF(destroy, "eglDestroyImageKHR");
#undef GF
  const unsigned char *(*gl_string)(unsigned);
  *(void **)&gl_string = gh ? dlsym(gh, "glGetString") : NULL;
  const char *vendor = gl_string ? (const char *)gl_string(G_VENDOR) : NULL;
  if (vendor && strstr(vendor, "Imagination")) {
    GP("EGL images: PowerVR driver, not used for single planes");
    return 1;
  }
  if (!gen || !bind || !del || !image || !gl_error || !finish || !create || !destroy) {
    GP("EGL images: functions missing");
    return 1;
  }
  static const struct {
    const char *name;
    int internal;
    unsigned format;
  } f[] = {
      {"RGBA", G_RGBA,
       G_RGBA},  // the check that images work at all; then one component, the first form the driver knows
      {"R8", 0x8229, 0x1903},
      {"RED", 0x1903, 0x1903},
      {"LUMINANCE", 0x1909, 0x1909},
  };
  static const int attr[] = {0x30D2, 1, 0x30BC, 0, E_NONE};  // image preserved, texture level 0: as ANGLE asks
  for (int i = 0; i < 4; i++) {
    unsigned t = 0;
    gen(1, &t);
    bind(0x0DE1, t);
    for (int n = 0; n < 8 && gl_error(); n++) {
    }
    image(0x0DE1, 0, f[i].internal, 64, 64, 0, f[i].format, G_UNSIGNED_BYTE, NULL);
    unsigned e = gl_error();
    if (e) {
      GP("EGL image: no %s texture (GL error 0x%x)", f[i].name, e);
      bind(0x0DE1, 0);
      del(1, &t);
      continue;
    }
    get_error();
    GP("EGL image of a %s texture: trying", f[i].name);
    void *im = create(dpy, ctx, 0x30B1, (void *)(uintptr_t)t, attr);
    GP("EGL image of a %s texture: %s (error 0x%x)", f[i].name, im ? "OK" : "refused", get_error());
    if (im) destroy(dpy, im);
    bind(0x0DE1, 0);
    del(1, &t);
    finish();
    if (i || !im) return !im;
  }
  return 1;
}
static int *probe_passed;  // shared with the child: set before the EGL image check, whose crash or hang must not turn
                           // the GPU off

// The EGL functions the probe uses.
static struct {
  void *(*gpa)(const char *);
  void *(*get_display)(void *), *(*get_pdisplay)(unsigned, void *, const void *),
      *(*get_pdisplay_ext)(unsigned, void *, const int *);
  unsigned (*initialize)(void *, int *, int *), (*get_configs)(void *, void **, int, int *);
  unsigned (*config_attrib)(void *, void *, int, int *), (*choose)(void *, const int *, void **, int, int *);
  unsigned (*bind_api)(unsigned), (*make_current)(void *, void *, void *, void *), (*terminate)(void *);
  unsigned (*destroy_surface)(void *, void *), (*destroy_context)(void *, void *);
  void *(*create_context)(void *, void *, void *, const int *), *(*create_pbuffer)(void *, void *, const int *);
  void *(*create_window)(void *, void *, void *, const int *);
  int (*get_error)(void);
  const char *(*query)(void *, int);
} egl;

// What the probe found.
struct probe_result {
  int wl_display_ok, window_ok, draw_ok, no_plane_images;
};

static int probe_load_egl(void) {
  void *h = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!h) {
    GP("dlopen libEGL.so.1: %s", dlerror());
    return 0;
  }
  *(void **)&egl.gpa = dlsym(h, "eglGetProcAddress");
#define EF(v, n)                                  \
  do {                                            \
    *(void **)&v = dlsym(h, n);                   \
    if (!v && egl.gpa) *(void **)&v = egl.gpa(n); \
  } while (0)
  EF(egl.get_display, "eglGetDisplay");
  EF(egl.initialize, "eglInitialize");
  EF(egl.get_error, "eglGetError");
  EF(egl.query, "eglQueryString");
  EF(egl.get_configs, "eglGetConfigs");
  EF(egl.config_attrib, "eglGetConfigAttrib");
  EF(egl.choose, "eglChooseConfig");
  EF(egl.bind_api, "eglBindAPI");
  EF(egl.create_context, "eglCreateContext");
  EF(egl.create_pbuffer, "eglCreatePbufferSurface");
  EF(egl.create_window, "eglCreateWindowSurface");
  EF(egl.make_current, "eglMakeCurrent");
  EF(egl.terminate, "eglTerminate");
  EF(egl.destroy_surface, "eglDestroySurface");
  EF(egl.destroy_context, "eglDestroyContext");
  EF(egl.get_pdisplay, "eglGetPlatformDisplay");
  *(void **)&egl.get_pdisplay_ext = egl.gpa ? egl.gpa("eglGetPlatformDisplayEXT") : NULL;
  if (!egl.get_pdisplay_ext) *(void **)&egl.get_pdisplay_ext = dlsym(h, "eglGetPlatformDisplayEXT");
  Dl_info di;
  if (egl.get_display && dladdr((void *)egl.get_display, &di))
    GP("eglGetDisplay is in %s", di.dli_fname ? di.dli_fname : "?");
  void *p1, *p2;
  EF(p1, "eglCreatePlatformWindowSurface");
  EF(p2, "eglCreatePlatformWindowSurfaceEXT");
  GP("entry points: eglGetPlatformDisplay %s, eglGetPlatformDisplayEXT %s, eglCreatePlatformWindowSurface %s, ...EXT "
     "%s",
     egl.get_pdisplay ? "yes" : "no", egl.get_pdisplay_ext ? "yes" : "no", p1 ? "yes" : "no", p2 ? "yes" : "no");
#undef EF
  if (!egl.get_display || !egl.initialize || !egl.get_error || !egl.query) {
    GP("core EGL functions missing");
    return 0;
  }
  const char *ce = egl.query(NULL, E_EXTENSIONS);
  if (ce)
    GP("client extensions: %s", ce);
  else
    GP("client extensions: none (error 0x%x)", egl.get_error());
  return 1;
}

// The first EGL display that can be initialized, with the Wayland display if possible.
static void *probe_display(struct wl_display *wd, struct probe_result *res) {
  struct {
    const char *name;
    int kind;
  } att[] = {
      {"eglGetPlatformDisplay(WAYLAND, wl_display)", 1},
      {"eglGetPlatformDisplayEXT(WAYLAND, wl_display)", 2},
      {"eglGetDisplay(wl_display)", 3},
      {"eglGetDisplay(EGL_DEFAULT_DISPLAY)", 4},
  };
  void *dpy = NULL;
  const char *dpy_name = NULL;
  for (unsigned i = 0; i < sizeof att / sizeof *att; i++) {
    int k = att[i].kind;
    void *d = NULL;
    if ((k == 1 && !egl.get_pdisplay) || (k == 2 && !egl.get_pdisplay_ext) || (k <= 3 && !wd)) {
      GP("%s: skipped", att[i].name);
      continue;
    }
    GP("%s: trying", att[i].name);
    egl.get_error();
    d = k == 1   ? egl.get_pdisplay(E_PLATFORM_WAYLAND, wd, NULL)
        : k == 2 ? egl.get_pdisplay_ext(E_PLATFORM_WAYLAND, wd, NULL)
                 : egl.get_display(k == 3 ? (void *)wd : NULL);
    int e1 = egl.get_error();
    if (!d) {
      GP("%s: EGL_NO_DISPLAY (error 0x%x)", att[i].name, e1);
      continue;
    }
    int ma = 0, mi = 0;
    unsigned ok = egl.initialize(d, &ma, &mi);
    int e2 = egl.get_error();
    GP("%s: display %p, eglInitialize %s, EGL %d.%d (error 0x%x)", att[i].name, d, ok ? "OK" : "FAILED", ma, mi, e2);
    if (ok && !dpy) {
      dpy = d;
      dpy_name = att[i].name;
      res->wl_display_ok = k <= 3;
    }
  }
  if (dpy)
    GP("using %s", dpy_name);
  else
    GP("no display could be initialized");
  return dpy;
}

static void probe_report(void *dpy) {
  const char *s;
  s = egl.query(dpy, E_VENDOR);
  GP("EGL vendor: %s", s ? s : "?");
  s = egl.query(dpy, E_VERSION);
  GP("EGL version: %s", s ? s : "?");
  s = egl.query(dpy, E_CLIENT_APIS);
  GP("EGL client APIs: %s", s ? s : "?");
  s = egl.query(dpy, E_EXTENSIONS);
  GP("EGL extensions: %s", s ? s : "?");

  int n = 0;
  if (egl.get_configs && egl.config_attrib && egl.get_configs(dpy, NULL, 0, &n) && n > 0) {
    void *cf[64];
    int m = n > 64 ? 64 : n;
    egl.get_configs(dpy, cf, m, &m);
    GP("configs: %d (first %d listed: id rgba depth stencil samples surface renderable)", n, m < 16 ? m : 16);
    for (int i = 0; i < m && i < 16; i++) {
      int v[9] = {0};
      static const int a[9] = {E_CONFIG_ID, E_RED,     E_GREEN,   E_BLUE,        E_ALPHA,
                               E_DEPTH,     E_STENCIL, E_SAMPLES, E_SURFACE_TYPE};
      for (int j = 0; j < 9; j++) egl.config_attrib(dpy, cf[i], a[j], &v[j]);
      int rt = 0;
      egl.config_attrib(dpy, cf[i], E_RENDERABLE, &rt);
      GP("  config %d: %d%d%d%d d%d s%d ms%d surf 0x%x rend 0x%x", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8],
         rt);
    }
  } else {
    GP("eglGetConfigs: none (error 0x%x)", egl.get_error());
  }
}

// A configuration for GLES2, NULL if there is none. *kind: 0 and 1 for windows and pbuffers, 2 pbuffers only, 3 windows
// only.
static void *probe_config(void *dpy, int *kind) {
  void *cfg = NULL;
  int nc = 0;
  static const int want[][13] = {
      {E_SURFACE_TYPE, E_WINDOW_BIT | E_PBUFFER_BIT, E_RENDERABLE, E_ES2_BIT, E_RED, 8, E_GREEN, 8, E_BLUE, 8, E_ALPHA,
       8, E_NONE},
      {E_SURFACE_TYPE, E_WINDOW_BIT | E_PBUFFER_BIT, E_RENDERABLE, E_ES2_BIT, E_RED, 5, E_GREEN, 6, E_BLUE, 5, E_NONE},
      {E_SURFACE_TYPE, E_PBUFFER_BIT, E_RENDERABLE, E_ES2_BIT, E_NONE},
      {E_SURFACE_TYPE, E_WINDOW_BIT, E_RENDERABLE, E_ES2_BIT, E_NONE},
  };
  int wi = 0;
  for (; wi < 4 && egl.choose; wi++)
    if (egl.choose(dpy, want[wi], &cfg, 1, &nc) && nc > 0) break;
  if (!cfg || nc <= 0) {
    GP("eglChooseConfig: nothing for GLES2 (error 0x%x)", egl.get_error());
    return NULL;
  }
  {
    int id = 0;
    if (egl.config_attrib) egl.config_attrib(dpy, cfg, E_CONFIG_ID, &id);
    GP("chosen config %d (%s)", id,
       wi == 0   ? "RGBA8888 window+pbuffer"
       : wi == 1 ? "RGB565 window+pbuffer"
       : wi == 2 ? "pbuffer only"
                 : "window only");
  }
  *kind = wi;
  return cfg;
}

// Window surface on a Wayland surface (what Chrome draws into). Created, never swapped or committed: no window shows.
static void probe_window(struct wl_compositor *c,
                         void *dpy,
                         void *cfg,
                         void *ctx,
                         int have_pbuffer,
                         struct probe_result *res) {
  static const char *const libs[] = {"libwayland-egl.so.1", "libwayland-egl.so", "libwayland-egl.so.0", "libEGL.so.1",
                                     "libmali.so.0",        "libmali.so.1",      "libmali.so"};
  void *(*wlegl_create)(void *, int, int) = NULL;
  void (*wlegl_destroy)(void *) = NULL;
  const char *from = NULL;
  for (unsigned i = 0; i < sizeof libs / sizeof *libs && !wlegl_create; i++) {
    void *lh = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
    if (!lh) continue;
    *(void **)&wlegl_create = dlsym(lh, "wl_egl_window_create");
    *(void **)&wlegl_destroy = dlsym(lh, "wl_egl_window_destroy");
    if (wlegl_create && wlegl_destroy)
      from = libs[i];
    else
      wlegl_create = NULL;
  }
  if (!wlegl_create) {
    GP("wl_egl_window_create: not found");
  } else {
    struct wl_surface *ws = wl_compositor_create_surface(c);
    void *ew = wlegl_create(ws, 64, 64);
    GP("wl_egl_window from %s: %s", from, ew ? "created" : "FAILED");
    if (ew) {
      void *es = egl.create_window ? egl.create_window(dpy, cfg, ew, NULL) : NULL;
      int e = egl.get_error();
      GP("eglCreateWindowSurface: %s (error 0x%x)", es ? "OK" : "FAILED", e);
      if (es) {
        GP("eglMakeCurrent (window surface)");
        unsigned mc = egl.make_current(dpy, es, es, ctx);
        GP("eglMakeCurrent (window surface): %s (error 0x%x)", mc ? "OK" : "FAILED", egl.get_error());
        res->window_ok = mc != 0;
        if (mc && !have_pbuffer) {
          res->draw_ok = gl_checks(egl.gpa, "window surface (not shown)");
          // LG's PowerVR driver has no pbuffers: the image check has to use this context, the only one there is
          if (res->draw_ok && res->wl_display_ok) {
            if (probe_passed) *probe_passed = 1;
            res->no_plane_images = refuses_plane_images(egl.gpa, dpy, ctx, egl.get_error);
          }
        }
        egl.make_current(dpy, NULL, NULL, NULL);
        if (egl.destroy_surface) egl.destroy_surface(dpy, es);
      }
      wlegl_destroy(ew);
    }
    wl_surface_destroy(ws);
  }
}

// Draws in a pbuffer and in a window that never shows.
static void probe_draw(void *dpy, struct wl_display *wd, struct wl_compositor *c, struct probe_result *res) {
  int kind;
  void *cfg = probe_config(dpy, &kind);
  if (!cfg) return;
  if (egl.bind_api) egl.bind_api(E_OPENGL_ES_API);
  static const int ctx_attr[] = {E_CONTEXT_CLIENT_VERSION, 2, E_NONE};
  GP("creating GLES2 context");
  void *ctx = egl.create_context && egl.make_current ? egl.create_context(dpy, cfg, NULL, ctx_attr) : NULL;
  if (!ctx) {
    GP("eglCreateContext FAILED (error 0x%x)", egl.get_error());
    return;
  }
  static const int pb_attr[] = {E_WIDTH, 16, E_HEIGHT, 16, E_NONE};
  void *pb = egl.create_pbuffer && kind != 3 ? egl.create_pbuffer(dpy, cfg, pb_attr) : NULL;
  if (!pb && kind != 3) GP("eglCreatePbufferSurface FAILED (error 0x%x)", egl.get_error());
  if (pb) GP("eglMakeCurrent (pbuffer)");
  if (pb && egl.make_current(dpy, pb, pb, ctx)) {
    res->draw_ok = gl_checks(egl.gpa, "pbuffer");
    egl.make_current(dpy, NULL, NULL, NULL);
  } else if (pb) {
    GP("eglMakeCurrent FAILED (error 0x%x)", egl.get_error());
  }

  if (wd && c && kind != 2) probe_window(c, dpy, cfg, ctx, pb != NULL, res);
  if (pb && res->wl_display_ok && res->window_ok && res->draw_ok) {
    if (probe_passed) *probe_passed = 1;
    if (egl.make_current(dpy, pb, pb, ctx)) {
      res->no_plane_images = refuses_plane_images(egl.gpa, dpy, ctx, egl.get_error);
      egl.make_current(dpy, NULL, NULL, NULL);
    }
  }
  if (pb && egl.destroy_surface) egl.destroy_surface(dpy, pb);
  if (egl.destroy_context) egl.destroy_context(dpy, ctx);
}

static int gpu_probe_child(void) {
  struct probe_result res = {0, 0, 0, 0};
  setenv("EGL_PLATFORM", "wayland", 1);  // as run.sh exports for Chrome
  gp_file("/sys/class/misc/mali0/device/gpuinfo");
  gp_file("/proc/driver/pvr/version");
  if (!probe_load_egl()) return 1;

  GP("connecting to wayland");
  struct wl_display *wd = wl_display_connect(NULL);
  struct probe pr;
  memset(&pr, 0, sizeof pr);
  if (wd) {
    wl_registry_add_listener(wl_display_get_registry(wd), &probe_reg_l, &pr);
    wl_display_roundtrip(wd);
  }
  GP("wayland %s, wl_compositor %s", wd ? "connected" : "connect FAILED", pr.c ? "yes" : "no");

  void *dpy = probe_display(wd, &res);
  if (dpy) {
    probe_report(dpy);
    probe_draw(dpy, wd, pr.c, &res);
    if (egl.terminate) egl.terminate(dpy);
  }
  if (wd) wl_display_disconnect(wd);
  if (!dpy) return 1;
  if (res.no_plane_images) {
    GP("done: PASS, but no EGL images of single planes");
    return 4;
  }
  int pass = res.wl_display_ok && res.window_ok && res.draw_ok;
  GP("done: %s (Wayland display %s, window surface %s, test draw %s)", pass ? "PASS" : "FAIL",
     res.wl_display_ok ? "yes" : "no", res.window_ok ? "yes" : "no", res.draw_ok ? "yes" : "no");
  return pass ? 0 : 1;
}

// 0 pass, 1 fail, 2 timed out, 3 crashed, 4 pass, but the driver refuses EGL images of single planes (or hangs there)
static int gpu_probe(int limit_ms) {
  GP("start");
  if (!probe_passed) {
    probe_passed = mmap(NULL, sizeof *probe_passed, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (probe_passed == MAP_FAILED) probe_passed = NULL;
  }
  if (probe_passed) *probe_passed = 0;
  pid_t p = fork();
  if (p == 0) _exit(gpu_probe_child());
  if (p < 0) {
    GP("fork failed");
    return 1;
  }
  int st = 0;
  for (int t = 0;; t += 50) {
    pid_t r = waitpid(p, &st, WNOHANG);
    if (r == p) break;
    if (r < 0 || t >= limit_ms) {
      kill(p, SIGKILL);
      waitpid(p, &st, 0);
      GP("TIMED OUT after %d ms: the step logged last did not finish", limit_ms);
      return probe_passed && *probe_passed ? 4 : 2;
    }
    struct timespec ts = {0, 50 * 1000000L};
    nanosleep(&ts, NULL);
  }
  if (WIFSIGNALED(st)) {
    GP("CRASHED with signal %d in the step logged last", WTERMSIG(st));
    return probe_passed && *probe_passed ? 4 : 3;
  }
  return WIFEXITED(st) && (WEXITSTATUS(st) == 0 || WEXITSTATUS(st) == 4) ? WEXITSTATUS(st) : 1;
}

// ---- GPU verdict files ----
// gpuprobe.result in /tmp: this boot's probe verdict (a slow or hanging driver costs that time once per boot).
// gpu.state in <app>/data (else /tmp): "crash" after Chrome crashed soon after an automatic GPU-on start, "bad" after
// the second such crash in a row. Then the GPU stays off on this TV. Both start with this launcher's build id, so a new
// app version probes and tries again.

// Linux before 4.1 looks for a place for a program's first part only and puts the rest right behind it (fixed by its
// commit a87938b2e246). With the usual memory layout only 128 MB are left there, and the browser needs 140: the kernel
// kills it before its first instruction (Linux 3.10 on webOS 3.4). The older
// layout starts at a third of the address space and goes up, so there is room. Chrome's own processes inherit it.
static int old_exec(void) {
  struct utsname u;
  int maj = 0, min = 0;
  return !uname(&u) && sscanf(u.release, "%d.%d", &maj, &min) == 2 && (maj < 4 || (maj == 4 && min < 1));
}

static const char cn_build_id[] = __DATE__ " " __TIME__;
static char gpu_state[700];
static int auto_gpu;
static int read_verdict(const char *path, char *out, size_t n) {
  char line[128];
  FILE *f = fopen(path, "r");
  int ok = 0;
  if (!f) return 0;
  if (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\n")] = 0;
    if (!strcmp(line, cn_build_id) && fgets(out, n, f)) {
      out[strcspn(out, "\n")] = 0;
      ok = 1;
    }
  }
  fclose(f);
  return ok;
}
// media.opts holds words separated by spaces or newlines: "webgpu=on" must not read as "gpu=on"
static int opt_word(const char *opts, const char *w) {
  size_t n = strlen(w);
  for (const char *p = opts; (p = strstr(p, w)); p += n)
    if ((p == opts || strchr(" \t\r\n", p[-1])) && (!p[n] || strchr(" \t\r\n", p[n]))) return 1;
  return 0;
}
// The last n lines of path into media.log, and into `also` when it is open.
static void log_tail(const char *path, int n, FILE *also) {
  char ring[20][200];
  int count = 0;
  if (n > 20) n = 20;
  FILE *f = fopen(path, "r");
  if (!f) {
    L("no %s", path);
    return;
  }
  while (fgets(ring[count % n], sizeof ring[0], f)) {
    char *line = ring[count % n];
    size_t len = strcspn(line, "\n");
    if (line[len] != '\n' && !feof(f)) {
      int c;
      while ((c = fgetc(f)) != EOF && c != '\n') {
      }
    }  // cut a long line
    line[len] = 0;
    count++;
  }
  fclose(f);
  int first = count > n ? count - n : 0;
  for (int i = first; i < count; i++) {
    L("browser.log: %s", ring[i % n]);
    if (also) fprintf(also, "%s\n", ring[i % n]);
  }
}
static int write_verdict(const char *path, const char *v) {
  FILE *f = fopen(path, "w");
  if (!f) return 0;
  fprintf(f, "%s\n%s\n", cn_build_id, v);
  fflush(f);
  fsync(fileno(f));  // it may be there to tell of a TV that hung next
  return fclose(f) == 0;
}

// ---- screen saver guard ----
// webOS starts its screen saver ~2-3 min after the last key press, also during a cast. tvpower
// only honours answers sent on the same luna connection that registered (as Kodi does), with clientName = the app id
// and the request's timestamp. This child does that: one luna handle (libhelpers if present,
// else its own: anonymous, then a com.webos.media.client.* name), subscribe, and on every request answer
// ack false while $tdir/playstate (patch 0049: playing media sessions) is above 0, or while TV Tools' "Screen saver"
// setting is Off ($tdir/keepscreen.json, tvtools_host), ack true otherwise.
// Lines go to media.log as "screensaver: ...". It ends when the launcher ends.
typedef struct LSHandle LSHandle;
typedef struct LSMessage LSMessage;
typedef struct {
  int error_code;
  char *message;
  const char *file;
  int line;
  const char *func;
  char pad[64];
} SSErr;
typedef bool (*SSFilter)(LSHandle *, LSMessage *, void *);
typedef struct {
  SSFilter cb;
  void *ud;
  void *unknown;
  int multiple;
  int pub;
  unsigned long tok;
} SSHCtx;  // libhelpers' HContext
static bool (*ss_reg)(const char *, LSHandle **, void *), (*ss_attach)(LSHandle *, void *, void *);
static bool (*ss_call)(LSHandle *, const char *, const char *, SSFilter, void *, unsigned long *, void *);
static bool (*ss_err_init)(void *);
static void (*ss_err_free)(void *);
static const char *(*ss_payload)(LSMessage *);
static int (*ss_hcall)(const char *, const char *, SSHCtx *);
static const char *(*ss_hmsg)(LSMessage *);
static int (*ss_hunreg)(SSHCtx *);
static bool (*ss_cancel)(LSHandle *, unsigned long, void *);
static SSHCtx *ss_sub_ctx;
static unsigned long ss_sub_tok;
static int ss_registered;
static LSHandle *ss_bus;
static int ss_via_helper, ss_logged;
static char ss_state[700], ss_keep[700], ss_client[200];
#define SSL(...)                                           \
  do {                                                     \
    if (ss_logged++ < 120) L("screensaver: " __VA_ARGS__); \
  } while (0)
static void hv_note(int state, const char *text) {
  hv_state = state;
  if (!text)
    unlink(hv_path);
  else if (!write_verdict(hv_path, text))
    L("hardware video: cannot write %s", hv_path);
  L("hardware video: state %s", text ? text : "cleared");
}
static void ss_err_reset(SSErr *e) {
  if (ss_err_free && e->message) ss_err_free(e);
  memset(e, 0, sizeof *e);
  if (ss_err_init) ss_err_init(e);
}
static const char *ss_text(LSMessage *m) {
  const char *p = ss_via_helper ? ss_hmsg(m) : ss_payload(m);
  return p ? p : "";
}
static bool ss_drop(LSHandle *h, LSMessage *m, void *u) {
  (void)h;
  (void)u;
  SSL("answer reply %.160s", ss_text(m));
  return true;
}
static int ss_send(const char *uri, const char *payload, SSFilter cb, int multiple) {
  if (ss_via_helper) {
    SSHCtx *c = calloc(1, sizeof *c);
    if (!c) return 0;  // kept: the helper hands it back on every reply
    c->cb = cb;
    c->multiple = multiple;
    c->pub = 1;
    if (ss_hcall(uri, payload, c) != 0) {
      free(c);
      return 0;
    }
    if (multiple) ss_sub_ctx = c;
    // cppcheck-suppress memleak
    // cppcheck-suppress memleak
    return 1;
  }
  SSErr e;
  memset(&e, 0, sizeof e);
  if (ss_err_init) ss_err_init(&e);
  unsigned long tok = 0;
  int ok = ss_call(ss_bus, uri, payload, cb, NULL, &tok, &e);
  if (!ok)
    SSL("%s failed: %s", uri, e.message ? e.message : "?");
  else if (multiple)
    ss_sub_tok = tok;
  ss_err_reset(&e);
  return ok;
}
// Registered only while media plays: webOS 4 never sends a request while a client is registered, so an always-on
// registration would also keep the screen saver away from a still page. Media counts as playing for a minute after it
// has stopped, because a live stream that reconnects stops for a few seconds, and the screen saver would then start and
// stay. After that the registration is cancelled, and webOS runs its normal timer. TV Tools' "Screen saver: Off" counts
// as playing for as long as it is set.
static int ss_playing(void) {
  static long long played_ms;
  int playing = 0;
  FILE *f = fopen(ss_state, "r");
  if (f) {
    if (fscanf(f, "%d", &playing) != 1) playing = 0;
    fclose(f);
  }
  if (playing > 0) played_ms = mono_ms();
  return played_ms && mono_ms() - played_ms < 60000;
}
// 1 while TV Tools' "Screen saver" setting is Off: keepscreen.json says true
static int ss_keep_on(void) {
  char b[128];
  FILE *f = fopen(ss_keep, "r");
  if (!f) return 0;
  size_t n = fread(b, 1, sizeof b - 1, f);
  fclose(f);
  b[n] = 0;
  return strstr(b, "true") != NULL;
}
// what keeps the screen saver away now: 0 nothing, 1 media playing, 2 TV Tools' setting
static int ss_reason(void) { return ss_playing() ? 1 : ss_keep_on() ? 2 : 0; }
static void ss_unregister(void) {
  if (!ss_registered) return;
  if (ss_via_helper) {
    if (ss_sub_ctx && ss_hunreg) ss_hunreg(ss_sub_ctx);
    ss_sub_ctx = NULL;
  }  // ctx leaked on purpose
  else if (ss_sub_tok && ss_cancel) {
    SSErr e;
    memset(&e, 0, sizeof e);
    if (ss_err_init) ss_err_init(&e);
    ss_cancel(ss_bus, ss_sub_tok, &e);
    ss_err_reset(&e);
    ss_sub_tok = 0;
  }
  ss_registered = 0;
  SSL("unregistered (nothing playing, screen saver allowed)");
}
static bool ss_on_request(LSHandle *h, LSMessage *m, void *u) {
  (void)h;
  (void)u;
  const char *p = ss_text(m);
  SSL("request %.200s", p);
  const char *t = strstr(p, "\"timestamp\"");
  if (!t) return true;
  t = strchr(t + 11, ':');
  if (!t) return true;
  t++;
  while (*t == ' ') t++;
  char ts[64];
  size_t n = 0;
  if (*t == '"') {
    ts[n++] = *t++;
    while (*t && *t != '"' && n < sizeof ts - 2) ts[n++] = *t++;
    if (*t == '"') ts[n++] = '"';
  } else
    while ((*t >= '0' && *t <= '9') && n < sizeof ts - 1) ts[n++] = *t++;
  ts[n] = 0;
  if (!n) return true;
  int why = ss_reason();
  char resp[400];
  snprintf(resp, sizeof resp, "{\"clientName\":\"%s\",\"ack\":%s,\"timestamp\":%s}", ss_client, why ? "false" : "true",
           ts);
  SSL("answer %s (%s)", resp, why == 1 ? "media playing" : why == 2 ? "TV Tools: screen saver off" : "nothing playing");
  ss_send("luna://com.webos.service.tvpower/power/responseScreenSaverRequest", resp, ss_drop, 0);
  return true;
}
static bool ss_on_register(LSHandle *h, LSMessage *m, void *u) {
  const char *p = ss_text(m);
  if (strstr(p, "\"timestamp\"")) return ss_on_request(h, m, u);
  SSL("register reply %.200s", p);
  return true;
}
static void screensaver_guard(const char *tdir) {
  signal(SIGCHLD, SIG_DFL);
  signal(SIGTERM, SIG_DFL);
  signal(SIGINT, SIG_DFL);
  signal(SIGHUP, SIG_DFL);
  pid_t parent = getppid();
  snprintf(ss_state, sizeof ss_state, "%s/playstate", tdir);
  snprintf(ss_keep, sizeof ss_keep, "%s/keepscreen.json", tdir);
  snprintf(ss_client, sizeof ss_client, "%s", app_id);
  void *G = dlopen("libglib-2.0.so.0", RTLD_NOW);
  void *ctx = NULL;
  int (*iter)(void *, int) = NULL;
  void *H = dlopen("libhelpers.so.2", RTLD_NOW);
  if (!H) H = dlopen("libhelpers.so", RTLD_NOW);
  if (H) {
    *(void **)&ss_hcall = dlsym(H, "HLunaServiceCall");
    *(void **)&ss_hmsg = dlsym(H, "HLunaServiceMessage");
    *(void **)&ss_hunreg = dlsym(H, "HUnregisterServiceCallback");
    if (ss_hcall && ss_hmsg) {
      ss_via_helper = 1;
      SSL("using libhelpers");
    }
  }
  if (!ss_via_helper) {
    void *Ls = dlopen("libluna-service2.so.3", RTLD_NOW);
    if (!Ls || !G) {
      SSL("luna/glib not found");
      _exit(0);
    }
    *(void **)&ss_reg = dlsym(Ls, "LSRegister");
    *(void **)&ss_attach = dlsym(Ls, "LSGmainAttach");
    *(void **)&ss_call = dlsym(Ls, "LSCall");
    *(void **)&ss_payload = dlsym(Ls, "LSMessageGetPayload");
    *(void **)&ss_cancel = dlsym(Ls, "LSCallCancel");
    *(void **)&ss_err_init = dlsym(Ls, "LSErrorInit");
    *(void **)&ss_err_free = dlsym(Ls, "LSErrorFree");
    void *(*ctx_new)(void) = dlsym(G, "g_main_context_new");
    void *(*loop_new)(void *, int) = dlsym(G, "g_main_loop_new");
    *(void **)&iter = dlsym(G, "g_main_context_iteration");
    if (!ss_reg || !ss_attach || !ss_call || !ss_payload || !ctx_new || !loop_new || !iter) {
      SSL("luna symbols missing");
      _exit(0);
    }
    const char *shortid = strrchr(app_id, '.') ? strrchr(app_id, '.') + 1 : app_id;
    char name[200];
    snprintf(name, sizeof name, "com.webos.media.client.%s.ss%d", shortid, (int)getpid());
    const char *tries[2] = {NULL, name};
    for (int i = 0; i < 2 && !ss_bus; i++) {
      SSErr e;
      memset(&e, 0, sizeof e);
      if (ss_err_init) ss_err_init(&e);
      LSHandle *hh = NULL;
      if (ss_reg(tries[i], &hh, &e) && hh) {
        ss_bus = hh;
        SSL("luna handle %s", tries[i] ? tries[i] : "(anonymous)");
      } else
        SSL("register %s refused: %d %s", tries[i] ? tries[i] : "(anonymous)", e.error_code,
            e.message ? e.message : "?");
      ss_err_reset(&e);
    }
    if (!ss_bus) _exit(0);
    ctx = ctx_new();
    void *loop = loop_new(ctx, 0);
    SSErr e;
    memset(&e, 0, sizeof e);
    if (ss_err_init) ss_err_init(&e);
    if (!ss_attach(ss_bus, loop, &e)) {
      SSL("attach failed: %s", e.message ? e.message : "?");
      _exit(0);
    }
    ss_err_reset(&e);
  }
  char reg[300];
  snprintf(reg, sizeof reg, "{\"subscribe\":true,\"clientName\":\"%s\"}", ss_client);
  int tick = 0, last_why = 0;
  while (getppid() == parent) {
    if (iter && ctx) {
      for (int n = 0; n < 16 && iter(ctx, 0); n++) {
      }
    }
    if (++tick % 10 == 0) {  // once a second
      int why = ss_reason();
      if (why) {
        if (!ss_registered) {
          if (ss_send("luna://com.webos.service.tvpower/power/registerScreenSaverRequest", reg, ss_on_register, 1)) {
            ss_registered = 1;
            SSL("registered (%s)", why == 1 ? "media playing" : "TV Tools: screen saver off");
          }
        } else if (why != last_why) {
          SSL("still registered (%s)", why == 1 ? "media playing" : "TV Tools: screen saver off");
        }
        last_why = why;
      } else if (ss_registered) {
        ss_unregister();
        last_why = 0;
      }
    }
    usleep(100 * 1000);
  }
  ss_unregister();
  _exit(0);
}
// READ-AHEAD (off with media.opts "readahead=off"). A start with nothing cached needs about 65 MB of the app's files.
// While run.sh prepares it, nobody uses the TV's flash memory, so this thread has the kernel read what comes next, in
// large pieces. When the browser runs, it goes on only where the flash memory was fast so far (RA_FAST): a slow one is
// then needed for what the browser itself asks for, and starts took longer with both. bin/readahead.list names the
// parts in the order of use ("offset length file"), recorded with tools/readahead for the build it ships with.
#define RA_FAST 50000  // bytes per millisecond (50 MB/s)
static char ra_app[512], ra_sh[256], ra_self[512];
static volatile pid_t ra_child;  // run.sh, which becomes the browser
static int ra_browser_runs(void) {
  char p[40], x[512];
  const pid_t c = ra_child;
  if (c <= 0) return 0;
  snprintf(p, sizeof p, "/proc/%d/exe", (int)c);
  ssize_t n = readlink(p, x, sizeof x - 1);
  if (n <= 0) return 1;
  x[n] = 0;
  return strcmp(x, ra_sh) && strcmp(x, ra_self);  // neither the shell any more nor this program before it
}
static void *read_ahead(void *arg) {
  const long long piece = 256 * 1024, t0 = mono_ms();
  char path[1024], name[256], now[256] = "", b;
  (void)arg;
  snprintf(path, sizeof path, "%s/bin/readahead.list", ra_app);
  FILE *f = fopen(path, "re");
  if (!f) return NULL;
  long long off, len, got = 0;
  int fd = -1, stop = 0, on = 0;
  while (!stop && fscanf(f, "%lld %lld %255s", &off, &len, name) == 3) {
    if (strcmp(name, now)) {
      if (fd >= 0) close(fd);
      snprintf(path, sizeof path, "%s/%s", ra_app, name);
      fd = open(path, O_RDONLY | O_CLOEXEC);
      snprintf(now, sizeof now, "%s", name);
    }
    for (; fd >= 0 && len > 0; off += piece, len -= piece) {
      if (!on && ra_browser_runs()) {
        on = got >= (mono_ms() - t0) * RA_FAST;
        if ((stop = !on)) break;
      }
      const size_t n = (size_t)(len < piece ? len : piece);
      readahead(fd, off, n);
      if (pread(fd, &b, 1, off + (off_t)n - 1) == 1) got += (long long)n;  // waits for the piece
    }
  }
  if (fd >= 0) close(fd);
  fclose(f);
  L("read ahead: %lld MB in %lld ms%s", got / 1000000, mono_ms() - t0, stop ? ", until the browser started" : "");
  return NULL;
}
static void read_ahead_start(const char *appdir, const char *self) {
  snprintf(ra_app, sizeof ra_app, "%s", appdir);
  snprintf(ra_self, sizeof ra_self, "%s", self);
  char *sh = realpath("/bin/sh", NULL);
  if (!sh) return;
  snprintf(ra_sh, sizeof ra_sh, "%s", sh);
  free(sh);
  pthread_t t;
  if (!pthread_create(&t, NULL, read_ahead, NULL)) pthread_detach(t);
}
// ---- TV Tools' native messaging host ("Screen saver: Off") ----
// Chrome starts bin/run with the
// extension's origin as its argument when TV Tools calls chrome.runtime.sendNativeMessage (host manifest from run.sh in
// <profile>/NativeMessagingHosts). One message on stdin (uint32 length in host byte order + JSON):
// {"keepScreenOn": true|false} -> $tdir/keepscreen.json, which the screen saver guard reads, and TV Tools reads back
// through a link in its own folder. The answer is the file's new content. Then this process ends.
#define TVTOOLS_ORIGIN "chrome-extension://ikkplgnegbekkbamfelhaeahnaddgnma/"
static int read_full(int fd, void *buf, size_t n) {
  size_t got = 0;
  while (got < n) {
    ssize_t r = read(fd, (char *)buf + got, n - got);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return 0;
    got += (size_t)r;
  }
  return 1;
}
static int write_full(int fd, const void *buf, size_t n) {
  size_t put = 0;
  while (put < n) {
    ssize_t r = write(fd, (const char *)buf + put, n - put);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return 0;
    put += (size_t)r;
  }
  return 1;
}
static int tvtools_reply(const char *json) {
  uint32_t n = (uint32_t)strlen(json);
  return write_full(1, &n, sizeof n) && write_full(1, json, n) ? 0 : 1;
}
static int tvtools_host(const char *tdir, const char *origin) {
  if (strcmp(origin, TVTOOLS_ORIGIN)) return tvtools_reply("{\"error\":\"not TV Tools\"}");
  uint32_t n = 0;
  char msg[1024];
  if (!read_full(0, &n, sizeof n) || n == 0 || n >= sizeof msg || !read_full(0, msg, n)) return 1;
  msg[n] = 0;
  const char *k = strstr(msg, "\"keepScreenOn\"");
  if (k) {
    k = strchr(k + 14, ':');
    if (k) {
      k++;
      while (*k == ' ' || *k == '\t' || *k == '\n' || *k == '\r') k++;
    }
  }
  if (!k || (strncmp(k, "true", 4) && strncmp(k, "false", 5))) return tvtools_reply("{\"error\":\"unknown message\"}");
  const char *v = *k == 't' ? "{\"keepScreenOn\": true}" : "{\"keepScreenOn\": false}";
  char path[700], tmp[720];
  snprintf(path, sizeof path, "%s/keepscreen.json", tdir);
  snprintf(tmp, sizeof tmp, "%s.%d", path, (int)getpid());
  FILE *f = fopen(tmp, "w");
  int ok = f && fprintf(f, "%s\n", v) > 0;
  if (f && fclose(f)) ok = 0;
  if (!ok || rename(tmp, path)) {
    unlink(tmp);
    return tvtools_reply("{\"error\":\"keepscreen.json not written\"}");
  }
  return tvtools_reply(v);
}

// SIGUSR1 / SIGUSR2 come from Chrome (patch 0017, which finds us through CN_LAUNCHER_PID): show "Press Back again to
// exit", and end the app (Chrome quit; if it is still running 3 s later it gets SIGTERM, after 8 s SIGKILL).
static volatile sig_atomic_t got_chld, got_term, got_toast, got_quit;
static void on_sig(int s) {
  if (s == SIGCHLD)
    got_chld = 1;
  else if (s == SIGUSR1)
    got_toast = 1;
  else if (s == SIGUSR2)
    got_quit = 1;
  else
    got_term = s;
}

// On webOS 4.4.3 the old loader can abort while creating a thread and
// loading a library concurrently. Only this exact startup failure is
// eligible for one retry. Never retry an ordinary status 127 or a crash.
static int tls_loader_abort(const char *path, const struct stat *before) {
  static const char reason[] =
      "Inconsistency detected by ld.so: dl-tls.c: 493: _dl_allocate_tls_init: "
      "Assertion `listp->slotinfo[cnt].gen <= GL(dl_tls_generation)' failed!";
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return 0;
  struct stat st;
  char buf[4096 + 1];
  ssize_t n = -1;
  if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
      (before->st_ino != st.st_ino || before->st_size != st.st_size || before->st_mtim.tv_sec != st.st_mtim.tv_sec ||
       before->st_mtim.tv_nsec != st.st_mtim.tv_nsec)) {
    off_t offset = st.st_size > 4096 ? st.st_size - 4096 : 0;
    n = pread(fd, buf, 4096, offset);
  }
  close(fd);
  if (n <= 0) return 0;
  while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) --n;
  buf[n] = 0;
  const ssize_t start = n - (ssize_t)(sizeof reason - 1);
  return start >= 0 && (!start || buf[start - 1] == '\n') && !memcmp(buf + start, reason, sizeof reason - 1);
}

// run.sh removes stale profile locks. Do not run it again if a browser
// process survived the loader abort.
static int browser_gone(const char *app) {
  char path[720];
  struct stat chrome, proc;
  snprintf(path, sizeof path, "%s/browser/chrome", app);
  if (stat(path, &chrome) != 0) return 0;
  DIR *dir = opendir("/proc");
  if (!dir) return 0;
  struct dirent *d;
  int gone = 1;
  while ((d = readdir(dir))) {
    if (d->d_name[0] < '0' || d->d_name[0] > '9') continue;
    snprintf(path, sizeof path, "/proc/%s/exe", d->d_name);
    if (stat(path, &proc) == 0 && proc.st_dev == chrome.st_dev && proc.st_ino == chrome.st_ino) {
      gone = 0;
      break;
    }
  }
  closedir(dir);
  return gone;
}

// Chromium's "Relaunch": it ends with this exit code, and this launcher starts from the beginning. A browser started by
// Chromium itself would be no child of the app and would have no window.
enum { EXIT_RELAUNCH = 41 };  // CHROME_RESULT_CODE_NORMAL_EXIT_RELAUNCH_REQUESTED

// Chromium's settings file, from the --user-data-dir run.sh started the browser with ("" when unknown).
static void find_local_state(pid_t browser, char *path, size_t size) {
  static char args[65536];
  char name[40];
  const char opt[] = "--user-data-dir=";
  snprintf(name, sizeof name, "/proc/%d/cmdline", (int)browser);
  FILE *f = fopen(name, "re");
  size_t n = f ? fread(args, 1, sizeof args - 1, f) : 0;
  if (f) fclose(f);
  args[n] = 0;
  for (const char *a = args; a < args + n; a += strlen(a) + 1)
    if (!strncmp(a, opt, sizeof opt - 1)) snprintf(path, size, "%s/Local State", a + sizeof opt - 1);
}

// Was the browser about to relaunch? A SIGTERM while it quits (a slow TV, see hurry_quit) takes the exit code away, but
// this setting stays until the next start.
static int restart_wanted(const char *local_state) {
  struct stat st;
  FILE *f = *local_state ? fopen(local_state, "re") : NULL;
  if (!f) return 0;
  char *s = !fstat(fileno(f), &st) && st.st_size < 8 << 20 ? malloc(st.st_size + 1) : NULL;
  int yes = 0;
  if (s) {
    s[fread(s, 1, st.st_size, f)] = 0;
    yes = strstr(s, "\"was\":{\"restarted\":true") != NULL;
    free(s);
  }
  fclose(f);
  return yes;
}

static void relaunch(const char *exe, char **env) {
  char name[] = "bin/run";
  char *args[] = {name, NULL};  // without the address the app was started with
  L("relaunch");
  for (int fd = 3; fd < 1024; fd++) close(fd);
  execve(exe, args, env);
}

// $tdir/media.opts: troubleshooting options, separated by spaces or new lines (run.sh reads more of them)
//   nohw                   no hardware video
//   gpuprobe, nogpuprobe   GPU report at every start, never
//   noss                   no screen saver guard
//   readahead=off          no read-ahead
//   smp=game               NDL's game-streaming player
//   smp=ndl                webOS 3.9 and 4: NDL API 1 instead of the direct player
//   smp=direct             webOS 5 and newer: the direct player
//   startpts=off|plain     see start_mode
//   live=off               live video (WebRTC) in software
//   esaudio=off|aac|on     compressed audio: none, AAC only, on (webOS 4)
//   dolby=off, hdr=off     no Dolby audio, no HDR
//   hwvideo=on             webOS 3: LG's player again after a failure
static void read_opts(const char *tdir, char *opts, size_t size) {
  char path[700];
  snprintf(path, sizeof path, "%s/media.opts", tdir);
  // the whole file (run.sh reads its options from any line), newlines shown as spaces in the log
  FILE *of = fopen(path, "r");
  if (of) {
    size_t n = fread(opts, 1, size - 1, of);
    opts[n] = 0;
    fclose(of);
    for (char *c = opts; *c; c++)
      if (*c == '\n') *c = ' ';
  }
}

// Looks for LG's players: sets ndl_mode, and returns whether the direct player with ACB (webOS 3 and 4) is there.
static int find_players(const char *ad, const char *opts) {
  int hv_on = strstr(opts, "hwvideo=on") != NULL, sf_found = 0;
  ndl_mode = ndl_open_lib();
  if (!ndl_mode || (ndl_mode == 1 && !strstr(opts, "smp=ndl"))) sf_found = sf_setup(1, 1);
  if (sf_found && (!ndl_mode || sf_old_text)) {  // webOS 3: 3.4 has no NDL, 3.9 has
    char v[128] = "";
    snprintf(hv_path, sizeof hv_path, "%s/data/hwvideo.state", ad);
    hv_state = read_verdict(hv_path, v, sizeof v) && !strcmp(v, "ok") ? HV_OK : HV_NEW;
    if (v[0] && hv_state == HV_NEW && !hv_on) {
      L("hardware video: %s, %s at an earlier try (%s; media.opts hwvideo=on tries again)",
        ndl_mode ? "NDL's player" : "off",
        strcmp(v, "trying") ? "LG's direct player failed" : "the TV or the launcher hung", hv_path);
      sf_found = 0;
      hv_state = HV_NONE;
    } else {
      sf_guard = 1;
      ndl_mode = 1;
    }
  }
  if (ndl_mode && (hv_on || hv_state == HV_NEW)) {
    char hp[700];
    snprintf(hp, sizeof hp, "%s/data/hwvideo.log", ad);
    hv_lines = 400;
    hv_log = fopen(hp, "we");
    L("hardware video: first tries, %s%s", hv_log ? "log copy in " : "no log copy: ", hv_log ? hp : strerror(errno));
  }
  return sf_found;
}

// The socket for the renderers' streams, -1 without one.
static int listen_media(const char *path) {
  int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
  unlink(path);
  if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 8)) {
    L("socket %s: %s", path, strerror(errno));
    close(ls);
    return -1;
  }
  setenv("CN_MEDIA_SOCK", path, 1);
  return ls;
}

// Chooses the player and tells Chromium what it can take.
static void setup_player(const char *opts, int sf_found) {
  // the direct player: by default on webOS 3 and 4 (no NDL, or NDL API 1), with ACB; media.opts "smp=ndl" keeps NDL.
  // On webOS 5+ only with media.opts "smp=direct" (tests), with the exported window.
  if (ndl_mode == 1)
    sf_mode = sf_found ? SF_ACB : SF_OFF;
  else if (ndl_mode == 2 && strstr(opts, "smp=direct"))
    sf_mode = sf_setup(0, 0) ? SF_WINDOW : SF_OFF;
  L("direct player: %s", sf_mode == SF_ACB ? "on (ACB)" : sf_mode == SF_WINDOW ? "on (exported window)" : "off");
  // API 1 has no exported window, so the compositor probe is only for API 2
  if (ndl_mode == 2) exported_set_property = probe_set_property();
  setenv("CN_EXPORTED_SET_PROPERTY", exported_set_property ? "1" : "0", 1);
  // patch 0073: LG's buffered player plays each block at its time, so the renderer sends audio further ahead
  // (CN_MEDIA_BUFFERED); compressed audio only on BUFFERSTREAM through NDL
  player_late = ndl_mode == 2 && sf_mode == SF_OFF;
  if (sf_mode == SF_OFF) {
    es_setup(opts);
    hdr_setup(opts);
  } else
    es_setup_direct(opts);
  int buffered = sf_mode != SF_OFF || (ndl_mode == 2 && smp_buffer && smp_has_feed());
  if (buffered && start_mode == 1) hold_enabled = hold_setup(opts);
  if (buffered) setenv("CN_MEDIA_BUFFERED", "1", 1);
  setenv("CN_NDL_CLOSE_ACK", "1", 1);
  const char *override = getenv("CN_NDL_RATE");
  const char *refill = getenv("CN_NDL_REFILL");
  int control = buffered && ndl_mode == 2 && sf_mode == SF_OFF &&
                player_sym((void **)&smp_ready, "_ZN17StarfishMediaAPIs15isLoadCompletedEv");
  // Keep the stock 1x load options unless hardware speed was requested.
  int want_rate = override ? !strcmp(override, "1") : opt_word(opts, "ndl-rate=on");
  rate_enabled = control && want_rate && !opt_word(opts, "ndl-rate=off") &&
                 player_sym((void **)&smp_setrate, "_ZN17StarfishMediaAPIs11SetPlayRateEPKc");
  refill_enabled = control && !opt_word(opts, "ndl-refill=off") && (!refill || strcmp(refill, "0")) && pause_symbols();
  setenv("CN_NDL_PRIME", refill_enabled && !opt_word(opts, "ndl-prime=off") ? "1" : "0", 1);
  if (refill_enabled)
    setenv("CN_NDL_REFILL", "1", 1);
  else
    unsetenv("CN_NDL_REFILL");
  if (rate_enabled)
    setenv("CN_NDL_RATE", "1", 1);
  else
    unsetenv("CN_NDL_RATE");
  // patch 0108: live video needs NDL API 2's own player (webOS 5+)
  if (ndl_mode == 2 && sf_mode == SF_OFF && !strstr(opts, "live=off"))
    setenv("CN_MEDIA_LIVE", "1", 1);
  else
    unsetenv("CN_MEDIA_LIVE");
  L("buffered player: %s", buffered ? "yes, audio lead 500 ms" : "no (NDL's game player)");
}

// A "bad" from an earlier start is kept as hw.state.prev and every start tries hardware video again; a failure turns
// it off for the rest of that session only.
static void keep_hw_state(const char *tdir) {
  snprintf(hw_state, sizeof hw_state, "%s/hw.state", tdir);
  FILE *hf = fopen(hw_state, "r");
  char hv[8] = {0};
  if (hf) {
    int bad = fgets(hv, sizeof hv, hf) && !strncmp(hv, "bad", 3);
    fclose(hf);
    char prev[720];
    snprintf(prev, sizeof prev, "%s.prev", hw_state);
    rename(hw_state, prev);
    if (bad)
      L("hw.state: an NDL API 1 call failed at an earlier start (see lastlog.prev/media.log); trying hardware video "
        "again");
  }
}

// GPU: run.sh adds --disable-gpu when CN_GPU=off. media.opts "gpu=on" / "gpu=off" override the check (tests).
static void decide_gpu(const char *ad, const char *tdir, const char *opts) {
  const char *why;
  int on;
  int ran_probe = 0;
  char res_path[700], v[128];
  snprintf(res_path, sizeof res_path, "%s/gpuprobe.result", tdir);
  {
    char d[640];
    snprintf(d, sizeof d, "%s/data", ad);
    if (!access(d, W_OK))
      snprintf(gpu_state, sizeof gpu_state, "%s/gpu.state", d);
    else
      snprintf(gpu_state, sizeof gpu_state, "%s/gpu.state", tdir);
  }
  if (opt_word(opts, "gpu=on")) {
    on = 1;
    why = "media.opts gpu=on";
  } else if (opt_word(opts, "gpu=off")) {
    on = 0;
    why = "media.opts gpu=off";
  } else if (read_verdict(gpu_state, v, sizeof v) && !strncmp(v, "bad", 3)) {
    on = 0;
    why = "two early crashes with GPU enabled (gpu.state)";
  } else {
    int r = egl_platform_display_check();
    on = r == 0;
    why = r == 0 ? "eglGetPlatformDisplay found" : r == 2 ? "no libEGL.so.1" : "EGL check failed";
    if (r == 1) {
      // Native EGL working is a prerequisite for ANGLE. The probe also catches a hanging driver.
      int pr;
      if (strstr(opts, "nogpuprobe")) {
        on = 0;
        why = "EGL 1.4 driver, GPU probe turned off (nogpuprobe)";
      } else {
        int cached = !strstr(opts, "gpuprobe") && read_verdict(res_path, v, sizeof v) && v[0] >= '0' && v[0] <= '4';
        if (cached)
          pr = v[0] - '0';
        else {
          char b[8];
          pr = gpu_probe(4000);
          ran_probe = 1;
          snprintf(b, sizeof b, "%d", pr);
          write_verdict(res_path, b);
        }
        if (pr == 4) {
          L("gpu: no EGL images of single planes, software video goes without them");
          setenv("CN_PLANE_IMAGES", "no", 1);
          pr = 0;
        }
        on = pr == 0;
        why = pr == 0   ? (cached ? "EGL 1.4 driver, GPU probe passed (this boot)" : "EGL 1.4 driver, GPU probe passed")
              : pr == 1 ? (cached ? "EGL 1.4 driver, GPU probe failed (this boot)" : "EGL 1.4 driver, GPU probe failed")
              : pr == 2 ? "EGL 1.4 driver, GPU probe timed out"
                        : "EGL 1.4 driver, GPU probe crashed";
      }
    }
    // The ANGLE backend can fail even when EGL 1.5 entry points exist. Count both automatic paths.
    auto_gpu = on;
  }
  setenv("CN_GPU", on ? "on" : "off", 1);
  L("gpu: %s (%s)", on ? "on" : "off", why);
  // a full report on any TV on request (media.opts "gpuprobe")
  if (!ran_probe && strstr(opts, "gpuprobe") && !strstr(opts, "nogpuprobe")) gpu_probe(4000);
}

static void catch_signals(void) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = on_sig;
  sigaction(SIGCHLD, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGHUP, &sa, NULL);
  sigaction(SIGUSR1, &sa, NULL);
  sigaction(SIGUSR2, &sa, NULL);
}

// The browser's process, before it is one.
static void run_browser(pid_t launcher, int ls, int retried, char *script, int argc, char **argv) {
  // The browser ends with the launcher (a crash or a kill). Left running, it has no window (LSM shows only the
  // launched app's process tree) but keeps the profile, and every next start of the app ends within seconds:
  // run.sh removes the profile's Singleton files, so the new Chrome opens a profile that is still in use.
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  if (getppid() != launcher) _exit(127);  // the launcher ended before prctl()
  if (ls >= 0) close(ls);
  if (retried && setenv("CN_LOADER_RETRY", "1", 1)) _exit(127);
  if (old_exec()) personality(personality(0xffffffff) | ADDR_COMPAT_LAYOUT);
  char **av = calloc(argc + 3, sizeof *av);
  if (!av) _exit(127);
  av[0] = "sh";
  av[1] = script;
  for (int i = 1; i < argc; i++) av[i + 1] = argv[i];
  execv("/bin/sh", av);
  _exit(127);
}

// Chrome is quitting since `since`: stops it if that takes too long. Returns the last step: 1 SIGTERM, 2 SIGKILL.
static int hurry_quit(const struct timespec *since, pid_t child, int step) {
  struct timespec n;
  clock_gettime(CLOCK_MONOTONIC, &n);
  long ms = (n.tv_sec - since->tv_sec) * 1000 + (n.tv_nsec - since->tv_nsec) / 1000000;
  if (ms >= 8000 && step < 2) {
    L("chrome still running %ld ms after quitting: SIGKILL", ms);
    kill(child, SIGKILL);
    return 2;
  }
  if (ms >= 3000 && step < 1) {
    L("chrome still running %ld ms after quitting: SIGTERM", ms);
    kill(child, SIGTERM);
    return 1;
  }
  return step;
}

static int media_seen;  // a renderer has connected

// Waits for the renderers and the compositor, and handles what they sent.
static void serve(int ls) {
  struct pollfd pf[MAXC + 2];
  int n = 0, wl_idx = -1, cmap[MAXC + 2];
  if (ls >= 0) {
    pf[n].fd = ls;
    pf[n].events = POLLIN;
    cmap[n++] = -1;
  }
  if (dpy) {
    wl_display_flush(dpy);
    pf[n].fd = wl_display_get_fd(dpy);
    pf[n].events = POLLIN;
    wl_idx = n;
    cmap[n++] = -2;
  }
  for (int i = 0; i < MAXC; i++)
    if (cl[i].fd >= 0) {
      pf[n].fd = cl[i].fd;
      pf[n].events = POLLIN;
      cmap[n++] = i;
    }
  int r = poll(pf, n, media_wait(vol_wait()));
  if (r < 0) return;
  vol_answer();
  sf_watch();
  load_watch();
  for (int k = 0; k < n; k++) {
    if (!pf[k].revents) continue;
    if (cmap[k] == -1) {
      int c = accept4(ls, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
      if (c < 0) continue;
      int slot = -1;
      for (int i = 0; i < MAXC; i++)
        if (cl[i].fd < 0) {
          slot = i;
          break;
        }
      if (slot < 0) {
        close(c);
        continue;
      }
      media_seen = 1;
      cl[slot].fd = c;
    } else if (k == wl_idx) {
      if (wl_display_dispatch(dpy) < 0) {
        L("wayland connection lost");
        stream_close("wayland");
        wl_display_disconnect(dpy);
        dpy = NULL;
        comp = NULL;
        foreign = NULL;
        exported = NULL;
        window_id[0] = 0;
      }
    } else {
      struct client *client = &cl[cmap[k]];
      if (pf[k].revents & (POLLHUP | POLLERR | POLLNVAL))
        client_drop(client);
      else
        client_read(client);
    }
  }
  rate_tick();
  feed_tick();
}

// Keeps Chrome's last words after an early end: the next start truncates browser.log and media.log, so they also go to
// early-exit.log next to gpu.state (flash when the app folder is writable).
static void keep_last_words(const char *tdir, int status, long secs) {
  char bl[700], ee[720];
  snprintf(bl, sizeof bl, "%s/browser.log", tdir);
  snprintf(ee, sizeof ee, "%.*s/early-exit.log", (int)(strrchr(gpu_state, '/') - gpu_state), gpu_state);
  FILE *ef = fopen(ee, "w");
  struct utsname u;
  if (ef)
    fprintf(ef, "status %d after %ld s, launcher %s, Linux %s\n", status, secs, cn_build_id,
            uname(&u) ? "?" : u.release);
  log_tail(bl, 20, ef);
  if (ef) fclose(ef);
}

// Automatic GPU-on start that crashed soon after start: two in a row turn the GPU off for this launcher build.
// Only a crash signal counts. An error exit is Chrome refusing to start (seen once: status 1 after 0 s, the GPU
// never touched), and one crash can be a one-off. A run that does not crash early clears the count. Delete
// gpu.state (or install a new version) to try the GPU again.
static void count_gpu_crash(int status, long secs, int closed) {
  int sig = WIFSIGNALED(status) && !closed ? WTERMSIG(status) : 0;  // a close by webOS also clears the count
  int crashed = sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGABRT || sig == SIGFPE || sig == SIGTRAP;
  char v[128];
  int again = read_verdict(gpu_state, v, sizeof v) && !strncmp(v, "crash", 5);
  if (secs < 60 && crashed && again) {
    char v2[96];
    snprintf(v2, sizeof v2, "bad (signal %d after %ld s, second crash)", sig, secs);
    if (write_verdict(gpu_state, v2)) {
      L("gpu: Chrome crashed again after %ld s with the GPU on; the next start uses the GPU off (%s)", secs, gpu_state);
      toast("Chromium crashed twice with the GPU on and will draw without it");
    } else {
      L("gpu: Chrome crashed again after %ld s with the GPU on, but %s could not be written: the GPU stays on", secs,
        gpu_state);
    }
  } else if (secs < 60 && crashed) {
    char v2[96];
    snprintf(v2, sizeof v2, "crash (signal %d after %ld s)", sig, secs);
    L("gpu: Chrome crashed after %ld s with the GPU on; the GPU stays on unless the next start crashes too (%s %s)",
      secs, gpu_state, write_verdict(gpu_state, v2) ? "written" : "NOT written");
  } else if (again) {
    L("gpu: Chrome ran without an early crash; crash count cleared (%s)",
      unlink(gpu_state) ? "NOT removed" : "removed");
  }
}

int main(int argc, char **argv) {
  size_t n_env = 0;
  while (environ[n_env]) n_env++;
  char **first_env = calloc(n_env + 1, sizeof *first_env);  // for relaunch(): without what is set below
  if (first_env) memcpy(first_env, environ, n_env * sizeof *first_env);
  char exe[512] = {0};
  if (readlink("/proc/self/exe", exe, sizeof exe - 1) <= 0) snprintf(exe, sizeof exe, "%s", argv[0]);
  char dir[512];
  snprintf(dir, sizeof dir, "%s", exe);
  char *bin = dirname(dir);  // <app>/bin
  char appdir[512];
  snprintf(appdir, sizeof appdir, "%s", bin);
  char *ad = dirname(appdir);  // <app>
  char tmp[512];
  snprintf(tmp, sizeof tmp, "%s", ad);
  app_id = strdup(basename(tmp));
  char tdir[600], sock[700], logp[700], script[700];
  // Chrome starts bin/run as TV Tools' native messaging host (run.sh writes the host manifest): one message, then exit.
  // Before anything else here, so the running launcher's media.log isn't truncated.
  if (argc > 1 && !strncmp(argv[1], "chrome-extension://", 19)) {
    const char *rd = getenv("CN_RUN_DIR");  // from the running launcher
    if (rd && !strncmp(rd, "/tmp/", 5))
      snprintf(tdir, sizeof tdir, "%s", rd);
    else
      snprintf(tdir, sizeof tdir, "/tmp/%s", app_id);
    return tvtools_host(tdir, argv[1]);
  }
  int second_dir = pick_run_dir();
  snprintf(tdir, sizeof tdir, "%s", run_dir);
  setenv("CN_RUN_DIR", tdir, 1);
  snprintf(logp, sizeof logp, "%s/media.log", tdir);
  lg = fopen(logp, "w");
  crumb_setup();
  snprintf(sock, sizeof sock, "%s/media.sock", tdir);
  snprintf(script, sizeof script, "%s/run.sh", bin);
  if (tv_too_old(bin)) return 1;
  char opts[256] = {0};
  read_opts(tdir, opts, sizeof opts);
  smp_buffer = strstr(opts, "smp=game") == NULL;
  start_mode = strstr(opts, "startpts=off") ? 0 : strstr(opts, "startpts=plain") ? 2 : 1;
  if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/tmp/xdg", 1);
  L("cnrun app=%s script=%s opts=%s", app_id, script, opts);
  if (!strstr(opts, "readahead=off")) read_ahead_start(ad, exe);
  if (second_dir) L("/tmp/%s belongs to another user (made as root?), using %s", app_id, tdir);
  // LG's NDL registers its media pipeline with $APPID; without it the pipeline had appId "" and LG's media policy
  // kept the picture muted (sound played). SAM does not set it for native apps here.
  L("env APPID=%s", getenv("APPID") ? getenv("APPID") : "(unset)");
  setenv("APPID", app_id, 1);

  int ls = -1;
  // media.opts "nohw": no hardware video (troubleshooting, or test environments without LG's media stack)
  int sf_found = !getenv("CN_NO_HWVIDEO") && !strstr(opts, "nohw") && find_players(ad, opts);
  if (ndl_mode) {
    ndl_ok = 1;
    ls = listen_media(sock);
  }
  if (ls < 0) {
    unsetenv("CN_MEDIA_LIVE");
    unsetenv("CN_MEDIA_SOCK");
    unsetenv("CN_NDL_RATE");
    unsetenv("CN_NDL_REFILL");
    unsetenv("CN_NDL_PRIME");
    ndl_mode = 0;
  } else {
    setup_player(opts, sf_found);
  }
  // Chromium reads this before it starts: new, old (webOS 4, NDL API 1) or none (no hardware video)
  setenv("CN_NDL_API", ndl_mode == 2 ? "new" : ndl_mode == 1 ? "old" : "none", 1);
  L("ndl api: %s", getenv("CN_NDL_API"));
  keep_hw_state(tdir);
  decide_gpu(ad, tdir, opts);
  catch_signals();
  {
    char pid[16];
    snprintf(pid, sizeof pid, "%d", (int)getpid());
    setenv("CN_LAUNCHER_PID", pid, 1);
  }
  struct timespec t0;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  int closed = 0;     // by webOS
  int term_seen = 0;  // the browser has got a signal to end
  struct timespec quit_t = {0, 0};
  int quit_step = 0;  // 1 = SIGTERM sent, 2 = SIGKILL sent
  char local_state[700] = "";
  pid_t toast_pid = -1;
  pid_t launcher = getpid();
  const int old_loader = !strcmp(gnu_get_libc_version(), "2.24");
  char browser_log[700];
  snprintf(browser_log, sizeof browser_log, "%s/browser.log", tdir);
  struct stat previous_log = {0};
  if (old_loader) stat(browser_log, &previous_log);
  int retried = 0;
  pid_t ssg = -1;
  pid_t child;
start_browser:
  child = fork();
  if (child < 0) {
    L("cannot start browser: %s", strerror(errno));
    return 1;
  }
  if (child == 0) run_browser(launcher, ls, retried, script, argc, argv);
  ra_child = child;
  L("chrome wrapper pid %d, media socket %s%s", (int)child, ls >= 0 ? sock : "(off)",
    old_exec() ? ", older memory layout (Linux before 4.1)" : "");
  // screen saver guard (see screensaver_guard): media.opts "noss" turns it off
  if (!retried && !strstr(opts, "noss")) {
    ssg = fork();
    if (ssg == 0) {
      if (ls >= 0) close(ls);
      screensaver_guard(tdir);
      _exit(0);
    }
  }
  player_load();
  for (int i = 0; i < MAXC; i++) cl[i].fd = -1;
  int status = 0;
  for (;;) {
    if (got_term) {
      kill(child, got_term);
      got_term = 0;
      closed = term_seen = 1;
      if (hv_state == HV_TRYING) hv_note(HV_NEW, NULL);  // closed early, webOS may not wait for the player: not a hang
    }
    if (got_toast) {
      got_toast = 0;
      if (toast_pid < 0) {  // in a child: luna-send must not hold up the media socket
        toast_pid = fork();
        if (toast_pid == 0) {
          if (ls >= 0) close(ls);
          toast("Press Back again to exit");
          _exit(0);
        }
      }
    }
    if (got_quit) {
      got_quit = 0;
      if (!quit_t.tv_sec) {
        clock_gettime(CLOCK_MONOTONIC, &quit_t);
        L("chrome is quitting");
        find_local_state(child, local_state, sizeof local_state);
      }
    }
    if (quit_t.tv_sec) {
      quit_step = hurry_quit(&quit_t, child, quit_step);
      if (quit_step) term_seen = 1;
    }
    if (got_chld) {
      got_chld = 0;
      if (ssg > 0 && waitpid(ssg, NULL, WNOHANG) == ssg) ssg = -1;
      if (toast_pid > 0 && waitpid(toast_pid, NULL, WNOHANG) == toast_pid) toast_pid = -1;
      if (waitpid(child, &status, WNOHANG) == child) break;
    }
    serve(ls);
  }
  if (old_loader && !retried && !media_seen && !term_seen && !quit_t.tv_sec && !got_term && !got_quit &&
      WIFEXITED(status) && WEXITSTATUS(status) == 127) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec - t0.tv_sec < 15 && tls_loader_abort(browser_log, &previous_log) && browser_gone(ad) && !got_term &&
        !got_quit) {
      retried = 1;
      L("webOS loader aborted in _dl_allocate_tls_init, retrying startup once");
      goto start_browser;
    }
  }
  stream_close("exit");
  if (ssg > 0) {
    kill(ssg, SIGTERM);
    waitpid(ssg, NULL, 0);
  }
  if (ls >= 0) unlink(sock);
  L("chrome exited, status %d", status);
  if (first_env && !closed && !got_term &&
      ((WIFEXITED(status) && WEXITSTATUS(status) == EXIT_RELAUNCH) || (quit_step && restart_wanted(local_state)))) {
    relaunch(exe, first_env);
  }
  struct timespec t1;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  long secs = (long)(t1.tv_sec - t0.tv_sec);
  if (!term_seen && secs < 60 && status != 0) keep_last_words(tdir, status, secs);
  if (auto_gpu) count_gpu_crash(status, secs, term_seen);
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
