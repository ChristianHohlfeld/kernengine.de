// Backends (backend.h): where rollouts are collected and the update's parallel work runs.
#include "kern/lehrer/backend.h"
#include "kern/lehrer/checkpoint.h"

namespace kern::lehrer {

ThreadBackend::ThreadBackend(i32 workers, i32 environments, u64 seed, const EnvFactory& make, EnvPrepare prepare)
    : prepare_(std::move(prepare)), pool_(thread_pool(workers)) {
  const i32 total = max_of(1, environments), n = min_of(max_of(1, workers), total);
  groups_.resize(static_cast<std::size_t>(n));
  for (std::size_t w = 0; w < groups_.size(); ++w) {
    Group& g = groups_[w];
    const i32 k = static_cast<i32>(w), first = k * (total / n) + min_of(k, total % n);
    g.envs = make(first, total / n + (k < total % n ? 1 : 0), seed);
    for (auto& e : g.envs) {
      e->reset();
      e->stagger();   // (a training's start; a resumed one replays its episodes over this, load_episode)
      g.ptrs.push_back(e.get());
    }
    g.collector = Collector(seed, first);
  }
}

i32 ThreadBackend::environments() const {
  i32 n = 0;
  for (const Group& g : groups_) n += static_cast<i32>(g.ptrs.size());
  return n;
}

void ThreadBackend::collect(Ppo& learner, i32 steps, i32 iteration, std::vector<Rollout>& out) {
  std::vector<Ppo::Group> groups;
  for (Group& g : groups_) {
    if (prepare_)
      for (Env* e : g.ptrs) prepare_(*e, iteration);
    groups.push_back({&g.collector, &g.ptrs});
  }
  learner.collect_in_step(groups, steps, pool_, out);
}

std::vector<u8> ThreadBackend::save() const {
  checkpoint::Writer w;w.scalar(u32{1});w.scalar(static_cast<u32>(groups_.size()));
  for(const Group& g:groups_){
    w.scalar(static_cast<u32>(g.envs.size()));w.vector(g.collector.save());
    for(const auto& e:g.envs){
      const auto state=e->save_episode();if(state.empty())return {};
      w.vector(state);
    }
  }
  return std::move(w.bytes);
}
bool ThreadBackend::load(const u8* data,std::size_t size) {
  // Read every group's part first (in order), then each group replays its own ducks' episodes on its
  // own thread, as it collects: one after another on one thread, mag's 4088 ducks took hours.
  checkpoint::Reader r{data,size};
  u32 version=0,n=0;
  if(!r.scalar(version)||version!=1||!r.scalar(n)||n!=groups_.size())return false;
  std::vector<std::vector<u8>> collectors(groups_.size());
  std::vector<std::vector<std::vector<u8>>> episodes(groups_.size());
  for(std::size_t w=0;w<groups_.size();++w){
    const Group& g=groups_[w];
    if(!r.scalar(n)||n!=g.envs.size()||!r.vector(collectors[w],size))return false;
    episodes[w].resize(g.envs.size());
    for(auto& bytes:episodes[w])if(!r.vector(bytes,size))return false;
  }
  if(!r.end())return false;
  std::vector<u8> ok(groups_.size(),0);
  pool_(static_cast<i32>(groups_.size()), [&](i32 w) {
    Group& g=groups_[static_cast<std::size_t>(w)];
    const auto& c=collectors[static_cast<std::size_t>(w)];
    bool good=g.collector.load(c.data(),c.size(),g.envs.size());
    for(std::size_t i=0;good&&i<g.envs.size();++i){
      const auto& bytes=episodes[static_cast<std::size_t>(w)][i];
      good=g.envs[i]->load_episode(bytes.data(),bytes.size());
    }
    ok[static_cast<std::size_t>(w)]=good?1:0;
  });
  for(u8 v:ok)if(!v)return false;
  return true;
}

IterationStats train_iteration(Ppo& ppo, Backend& backend) {
  std::vector<Rollout> rollouts;
  backend.collect(ppo, ppo.config().steps_per_env, ppo.iteration(), rollouts);
  std::vector<const Rollout*> ptrs;
  for (const Rollout& r : rollouts) ptrs.push_back(&r);
  ppo.set_parallel(backend.update_parallel());
  return ppo.learn(ptrs);
}

}  // namespace kern::lehrer
