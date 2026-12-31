// Linux host test. Use the launcher socket parser and replace only the decoder calls.
#define main launcher_main
#include "../../package/launcher/cnrun.c"
#undef main
#include <assert.h>

static int full = 1, blocked, videos, audios, unloads;

static int video(void *data, unsigned size, long long pts) {
  ndl_feed_result = full ? FEED_FULL : FEED_OK;
  if (full) {
    ++blocked;
  } else {
    assert(pts == 9000);
    ++videos;
  }
  return 0;
}

static int audio(void *data, unsigned size, long long pts) {
  ndl_feed_result = FEED_OK;
  ++audios;
  return 0;
}

static int unload(void) {
  ++unloads;
  return 0;
}

static void send_packet(int fd, uint32_t type, const void *body, uint32_t len) {
  struct cn_hdr header = {type, len};
  assert(write(fd, &header, sizeof header) == sizeof header);
  assert(write(fd, body, len) == len);
}

static int pauses, plays, reject_pause, reject_play;
static _Bool pause_player(void *player) {
  ++pauses;
  return !reject_pause;
}
static _Bool play_player(void *player) {
  ++plays;
  return !reject_play;
}

static void set_playing(int peer, struct client *client, int playing) {
  struct {
    uint64_t token[2];
    int32_t playing, played;
  } state = {{17, 0}, playing, 1};
  send_packet(peer, CN_STATE, &state, sizeof state);
  client_read(client);
}

static void check_pause(int peer, struct client *client) {
  smp_self = client;
  smp_pause = pause_player;
  smp_play = play_player;
  hold_enabled = 1;
  for (int cancel = 0; cancel <= 1; ++cancel) {
    vol_reset();
    pauses = plays = 0;
    set_playing(peer, client, 0);
    set_playing(peer, client, 0);
    struct cn_hdr ack;
    assert(recv(peer, &ack, sizeof ack, MSG_DONTWAIT) == sizeof ack);
    assert(ack.type == CN_HOLD_PENDING && !ack.len && !pauses);
    if (cancel) set_playing(peer, client, 1);
    load_cb(0, 7300000000LL, NULL);
    load_cb(0, 7300000000LL, NULL);
    assert(pauses == !cancel && !plays);
    set_playing(peer, client, 1);
    assert(plays == !cancel);
    // Once a frame is visible, pause immediately even if no more frames arrive.
    set_playing(peer, client, 0);
    assert(pauses == 1 + !cancel);
    assert(recv(peer, &ack, sizeof ack, MSG_DONTWAIT) == sizeof ack);
    assert(ack.type == CN_HOLD_PENDING && !ack.len);
    load_cb(0, 7400000000LL, NULL);
    set_playing(peer, client, 1);
    assert(pauses == 1 + !cancel && plays == pauses);
    assert(recv(peer, &ack, sizeof ack, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    hold_end();
  }
  // A rejected Pause must not freeze the renderer. If Play fails after a
  // successful Pause, the renderer must be told to recover the decoder.
  struct cn_hdr ack;
  reject_pause = 1;
  set_playing(peer, client, 0);
  set_playing(peer, client, 1);
  assert(recv(peer, &ack, sizeof ack, MSG_DONTWAIT) == -1 && errno == EAGAIN);
  reject_pause = 0;
  set_playing(peer, client, 0);
  assert(recv(peer, &ack, sizeof ack, MSG_DONTWAIT) == sizeof ack);
  assert(ack.type == CN_HOLD_PENDING);
  reject_play = 1;
  set_playing(peer, client, 1);
  assert(recv(peer, &ack, sizeof ack, MSG_DONTWAIT) == sizeof ack);
  assert(ack.type == CN_FEED_STALL);
  reject_play = 0;
  hold_end();
  smp_self = NULL;
  vol_reset();
}

int main(void) {
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  struct client client = {.fd = pair[1]};
  ndl_mode = 2;
  ndl_vplay = video;
  ndl_aplay = audio;
  ndl_unload = unload;
  loaded = cur_playing = 1;
  cur_owner = client.fd;
  cur_token[0] = 17;
  check_pause(pair[0], &client);

  // A full video input must not hold audio or CLOSE behind a blocking retry.
  uint64_t frame[2] = {1000, 0};
  uint32_t close_request[5] = {17, 0, 0, 0, 1};
  send_packet(pair[0], CN_VIDEO, frame, sizeof frame);
  send_packet(pair[0], CN_AUDIO, frame, sizeof frame);
  send_packet(pair[0], CN_CLOSE, close_request, sizeof close_request);
  struct pollfd response = {.fd = pair[0], .events = POLLIN};
  long long start = mono_ms();
  do {
    client_read(&client);
  } while (!poll(&response, 1, 0));
  struct cn_hdr ack;
  assert(recv(pair[0], &ack, sizeof ack, MSG_WAITALL) == sizeof ack);
  assert(ack.type == CN_CLOSE && ack.len == 0);
  assert(blocked > 0 && audios == 1 && unloads == 1 && mono_ms() - start < 1000);

  // The next stream must not receive the old frame when video accepts data again.
  full = 0;
  loaded = cur_playing = 1;
  cur_owner = client.fd;
  frame[0] = 9000;
  send_packet(pair[0], CN_VIDEO, frame, sizeof frame);
  client_read(&client);
  feed_tick();
  assert(videos == 1);
  client_drop(&client);
  close(pair[0]);
  puts("PASS: pause, resume, rejected controls, audio and CLOSE during video backpressure, no stale video after reopen");
}
