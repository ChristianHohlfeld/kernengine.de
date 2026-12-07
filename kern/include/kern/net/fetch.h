// Asking for what lies at an address (kern/docs/app.md 8.): the bytes of a file, an image decoded to its pixels - from
// the web, from the page, from a folder. The program asks, goes on, and takes the answer when it is there: nothing waits
// for the network. Who fetches is the host the program runs in - the page of a game, the editor that plays a project
// (both: the browser's fetch, kern/web/kern.mjs), natively the files of file:// addresses and nothing else - so a
// program that reaches out does it the same way wherever it runs: the engine's, not its page's.
//
//   net::Fetches& f = engine.fetches();
//   const u32 id = f.bytes("https://tiles.example/14/8710/5779.pbf", 15000, true);
//   ...each frame:
//   if (f.state(id) == net::Got::done) { std::vector<u8> b; f.take(id, b); ... }   // (and f.status(id): its HTTP status)
//   else if (f.state(id) == net::Got::failed) ...                                   // (no answer, a timeout, no host)
//
// An image: f.image(url, 64, 64, 9000) - its pixels as RGBA, 4 bytes each, row after row from the top, as the image
// holds them (no colour conversion, not premultiplied), scaled by the host to 64 x 64 (0 x 0: as large as it is).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "kern/core/base.h"

namespace kern::net {

/// What came of a request so far.
enum class KERN_BLUEPRINT_TYPE Got : u8 { waiting, done, failed };

/// The answer to a request, as a host hands it over.
struct KERN_BLUEPRINT_TYPE FetchAnswer {
  Got got = Got::waiting;
  i32 status = 0;            // (the HTTP status - 200, 404 ...; 0: none, as for a file)
  std::vector<u8> bytes;     // (an image's: its pixels, RGBA)
  u32 width = 0, height = 0; // (an image's size)
  std::string why;           // (failed: why)
};

/// Who fetches: the platform's (platform_fetch_host) or one a program or a test gives (Fetches::set_host).
class FetchHost {
 public:
  virtual ~FetchHost() = default;
  /// Starts the request `id` (image: decoded, scaled to width x height unless both are 0; gunzip: bytes that are gzip are
  /// handed over inflated). Its answer comes through poll.
  virtual void start(u32 id, std::string_view url, bool image, u32 width, u32 height, u32 timeout_ms, bool gunzip) = 0;
  /// The answer of `id` so far: while it is waiting `out.got` stays waiting; once done or failed, the host hands it over
  /// and forgets it.
  virtual void poll(u32 id, FetchAnswer& out) = 0;
  /// The program does not want it any more.
  virtual void cancel(u32 id) = 0;
};
/// The platform's: in WebAssembly the page's fetch (kern_env fetch_*: kern/web/kern.mjs - the game's page and the
/// editor alike), natively file:// addresses read from their files (an image there: failed - nothing decodes it) and
/// every other address failed.
FetchHost& platform_fetch_host();

/// The requests of a program (Engine::fetches).
class Fetches {
 public:
  Fetches();
  Fetches(const Fetches&) = delete;
  Fetches& operator=(const Fetches&) = delete;
  /// Asks for the bytes at `url` (timeout_ms 0: 30 s; gunzip: bytes that are gzip are handed over inflated). Its id - 0
  /// when there is no address to ask.
  u32 bytes(const char* url, u32 timeout_ms, bool gunzip);
  /// Asks for the image at `url`, as its pixels (RGBA, 4 bytes each, from the top), scaled to width x height (0 x 0: as
  /// large as it is). Its id - 0 when there is no address to ask.
  u32 image(const char* url, u32 width, u32 height, u32 timeout_ms);
  /// What came of the request so far (an id it does not know: failed).
  Got state(u32 id);
  /// Its HTTP status once it is there (200, 404 ... - 0: none).
  i32 status(u32 id);
  /// Why it failed ("" while it did not).
  std::string why(u32 id);
  /// The answer of a request that is done: its bytes (an image's pixels) and an image's size; the request is forgotten.
  /// False: it is not done (waiting, failed, unknown) - `bytes` is left as it is.
  bool take(u32 id, std::vector<u8>& bytes, u32* width = nullptr, u32* height = nullptr);
  /// Forgets a request (one that is waiting is cancelled).
  void forget(u32 id);
  /// How many requests wait for their answer.
  u32 waiting();
  /// Who fetches (default: the platform's). `host` must outlive the requests; those that wait are asked of the host
  /// they were started with.
  void set_host(FetchHost& host);

 private:
  struct Request {
    FetchHost* host = nullptr;
    FetchAnswer answer;
  };
  Request* find(u32 id);
  void update(Request& r, u32 id);
  FetchHost* host_;
  u32 next_ = 1;
  std::map<u32, Request> requests_;
};

}  // namespace kern::net
