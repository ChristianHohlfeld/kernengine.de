// Asking for what lies at an address (kern/net/fetch.h): the program's requests and the platform's host - the page's
// fetch in WebAssembly, the files of file:// addresses natively.
#include "kern/net/fetch.h"

#include <cstdio>
#include <cstring>

#if defined(__wasm__)
#define KERN_ENV(name) __attribute__((import_module("kern_env"), import_name(#name)))
extern "C" {
// (the page's fetch, kern/web/kern.mjs): fetch_start begins request `id`; fetch_poll: 0 waiting, 1 done, 2 failed - once
// done or failed, fetch_size / fetch_status / fetch_width / fetch_height say what came and fetch_take copies the bytes
// (or, failed, the reason) and forgets it; fetch_cancel forgets one that waits
KERN_ENV(fetch_start) void kern_env_fetch_start(kern::u32 id, const char* url, kern::u32 length, kern::i32 image, kern::u32 width, kern::u32 height,
                                                kern::u32 timeout_ms, kern::i32 gunzip);
KERN_ENV(fetch_poll) kern::i32 kern_env_fetch_poll(kern::u32 id);
KERN_ENV(fetch_size) kern::u32 kern_env_fetch_size(kern::u32 id);
KERN_ENV(fetch_status) kern::i32 kern_env_fetch_status(kern::u32 id);
KERN_ENV(fetch_width) kern::u32 kern_env_fetch_width(kern::u32 id);
KERN_ENV(fetch_height) kern::u32 kern_env_fetch_height(kern::u32 id);
KERN_ENV(fetch_take) void kern_env_fetch_take(kern::u32 id, kern::u8* out, kern::u32 capacity);
KERN_ENV(fetch_cancel) void kern_env_fetch_cancel(kern::u32 id);
}
#endif

namespace kern::net {
namespace {

#if defined(__wasm__)
class PageFetch final : public FetchHost {
 public:
  void start(u32 id, std::string_view url, bool image, u32 width, u32 height, u32 timeout_ms, bool gunzip) override {
    kern_env_fetch_start(id, url.data(), static_cast<u32>(url.size()), image ? 1 : 0, width, height, timeout_ms, gunzip ? 1 : 0);
  }
  void poll(u32 id, FetchAnswer& out) override {
    const i32 got = kern_env_fetch_poll(id);
    if (got == 0) return;
    out.status = kern_env_fetch_status(id);
    out.width = kern_env_fetch_width(id);
    out.height = kern_env_fetch_height(id);
    std::vector<u8> b(kern_env_fetch_size(id));
    kern_env_fetch_take(id, b.data(), static_cast<u32>(b.size()));
    if (got == 1) {
      out.bytes = std::move(b);
      out.got = Got::done;
    } else {
      out.why.assign(b.begin(), b.end());
      out.got = Got::failed;
    }
  }
  void cancel(u32 id) override { kern_env_fetch_cancel(id); }
};
#else
/// file:// addresses: the file's bytes, read when the request starts (an image: failed - nothing natively decodes one).
class FileFetch final : public FetchHost {
 public:
  void start(u32 id, std::string_view url, bool image, u32, u32, u32, bool) override {
    FetchAnswer& a = answers_[id];
    a.got = Got::failed;
    constexpr std::string_view kFile = "file://";
    if (url.substr(0, kFile.size()) != kFile) { a.why = "no host fetches " + std::string(url) + " here (natively: file:// addresses)"; return; }
    if (image) { a.why = "natively no image is decoded (" + std::string(url) + ")"; return; }
    const std::string path(url.substr(kFile.size()));
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { a.why = path + ": no such file"; return; }
    std::vector<u8> b;
    u8 chunk[65536];
    for (std::size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) b.insert(b.end(), chunk, chunk + n);
    std::fclose(f);
    a.bytes = std::move(b);
    a.got = Got::done;
  }
  void poll(u32 id, FetchAnswer& out) override {
    const auto it = answers_.find(id);
    if (it == answers_.end()) return;
    out = std::move(it->second);
    answers_.erase(it);
  }
  void cancel(u32 id) override { answers_.erase(id); }

 private:
  std::map<u32, FetchAnswer> answers_;
};
#endif

}  // namespace

FetchHost& platform_fetch_host() {
#if defined(__wasm__)
  static PageFetch host;
#else
  static FileFetch host;
#endif
  return host;
}

Fetches::Fetches() : host_(&platform_fetch_host()) {}

u32 Fetches::bytes(const char* url, u32 timeout_ms, bool gunzip) {
  if (!url || !*url) return 0;
  const u32 id = next_++;
  Request& r = requests_[id];
  r.host = host_;
  r.host->start(id, url, false, 0, 0, timeout_ms ? timeout_ms : 30000, gunzip);
  return id;
}

u32 Fetches::image(const char* url, u32 width, u32 height, u32 timeout_ms) {
  if (!url || !*url) return 0;
  const u32 id = next_++;
  Request& r = requests_[id];
  r.host = host_;
  r.host->start(id, url, true, width, height, timeout_ms ? timeout_ms : 30000, false);
  return id;
}

Fetches::Request* Fetches::find(u32 id) {
  const auto it = requests_.find(id);
  if (it == requests_.end()) return nullptr;
  update(it->second, id);
  return &it->second;
}

void Fetches::update(Request& r, u32 id) {
  if (r.answer.got == Got::waiting) r.host->poll(id, r.answer);
}

Got Fetches::state(u32 id) {
  const Request* r = find(id);
  return r ? r->answer.got : Got::failed;
}

i32 Fetches::status(u32 id) {
  const Request* r = find(id);
  return r ? r->answer.status : 0;
}

std::string Fetches::why(u32 id) {
  const Request* r = find(id);
  if (!r) return "no such request";
  return r->answer.got == Got::failed ? r->answer.why : std::string();
}

bool Fetches::take(u32 id, std::vector<u8>& bytes, u32* width, u32* height) {
  Request* r = find(id);
  if (!r || r->answer.got != Got::done) return false;
  bytes = std::move(r->answer.bytes);
  if (width) *width = r->answer.width;
  if (height) *height = r->answer.height;
  requests_.erase(id);
  return true;
}

void Fetches::forget(u32 id) {
  const auto it = requests_.find(id);
  if (it == requests_.end()) return;
  if (it->second.answer.got == Got::waiting) it->second.host->cancel(id);
  requests_.erase(it);
}

u32 Fetches::waiting() {
  u32 n = 0;
  for (auto& [id, r] : requests_) {
    update(r, id);
    n += r.answer.got == Got::waiting ? 1 : 0;
  }
  return n;
}

void Fetches::set_host(FetchHost& host) { host_ = &host; }

}  // namespace kern::net
