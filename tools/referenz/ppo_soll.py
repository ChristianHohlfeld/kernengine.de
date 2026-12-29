#!/usr/bin/env python3
"""Two rounds of rsl_rl's own PPO on Kern's transitions: the numbers kern/tests holds Kern's learner against.

    KERN_PPO_DUMP=/tmp/kern.txt kern/tests/run.sh lehrer_learns_as_rsl_rl_does      (it writes the file)
    python3 tools/referenz/ppo_soll.py RSL_RL /tmp/kern.txt > kern/tests/ppo_rsl_rl.txt

RSL_RL   rsl_rl_lib 5.0.1's folder with rsl_rl/ in it (the version microduck_rl trains with: uv.lock). Needs torch
         and tensordict.

The test's environments cannot run in torch, so it writes what they did: observations, actions, rewards, ends. Here
rsl_rl's PPO is walked over them the way its OnPolicyRunner does (act, process_env_step, compute_returns, update),
beginning from the same weights, with the settings Pollen trains with (microduck_velocity_env_cfg.py: MicroduckRlCfg)
but for the network's size and one minibatch. What it says of each action, its normalisers, its networks after each
update go into the file. Run again when the test's case changes; nothing here is edited by hand.
"""
import sys

import torch

STEPS, ENVS = 6, 7


def main():
    sys.path.insert(0, sys.argv[1])
    from tensordict import TensorDict
    from rsl_rl.algorithms.ppo import PPO
    from rsl_rl.models.mlp_model import MLPModel
    from rsl_rl.storage import RolloutStorage

    kern = {}
    for line in open(sys.argv[2], encoding="utf-8"):
        name, *values = line.split()
        kern[name] = torch.tensor([float(v) for v in values], dtype=torch.float32)

    def seen(obs, critic):
        return TensorDict({"actor": obs, "critic": critic}, batch_size=[ENVS])

    groups = {"actor": ["actor"], "critic": ["critic"]}
    first = seen(kern["0_obs"].view(STEPS, ENVS, 3)[0], kern["0_critic_obs"].view(STEPS, ENVS, 4)[0])
    actor = MLPModel(first, groups, "actor", 2, hidden_dims=[8, 6], activation="elu", obs_normalization=True,
                     distribution_cfg={"class_name": "GaussianDistribution", "init_std": 1.0, "std_type": "scalar"})
    critic = MLPModel(first, groups, "critic", 1, hidden_dims=[7, 5], activation="elu", obs_normalization=True)

    def layers(model):
        return [m for m in model.mlp if isinstance(m, torch.nn.Linear)]

    with torch.no_grad():
        for name, model in (("actor", actor), ("critic", critic)):
            for l, layer in enumerate(layers(model)):
                layer.weight.copy_(kern[f"start_{name}_w{l}"].view(layer.in_features, layer.out_features).t())   # (Kern: input-major)
                layer.bias.copy_(kern[f"start_{name}_b{l}"])
    storage = RolloutStorage("rl", ENVS, STEPS, first, [2], "cpu")
    ppo = PPO(actor, critic, storage, num_learning_epochs=5, num_mini_batches=1, clip_param=0.2, gamma=0.99, lam=0.95, value_loss_coef=1.0,
              entropy_coef=0.01, learning_rate=1e-3, max_grad_norm=1.0, use_clipped_value_loss=True, schedule="adaptive", desired_kl=0.01)
    ppo.train_mode()
    out = {}

    def put(name, value):
        out[name] = value.detach().reshape(-1).tolist()

    for round_ in range(2):
        at = f"{round_}_"
        k = {n: kern[at + n] for n in ("obs", "critic_obs", "action", "reward", "terminal", "timeout", "last_obs", "last_critic_obs")}
        obs = torch.cat([k["obs"].view(STEPS, ENVS, 3), k["last_obs"].view(1, ENVS, 3)])
        privileged = torch.cat([k["critic_obs"].view(STEPS, ENVS, 4), k["last_critic_obs"].view(1, ENVS, 4)])
        action, reward = k["action"].view(STEPS, ENVS, 2), k["reward"].view(STEPS, ENVS)
        terminal, timeout = k["terminal"].view(STEPS, ENVS), k["timeout"].view(STEPS, ENVS)
        told = {"mean": [], "logp": [], "value": []}
        with torch.inference_mode():
            for t in range(STEPS):
                ppo.act(seen(obs[t], privileged[t]))
                # (the action is the one Kern drew: what rsl_rl keeps of its own draw is said of this one)
                ppo.transition.actions = action[t].clone()
                ppo.transition.actions_log_prob = ppo.actor.get_output_log_prob(ppo.transition.actions).detach()
                told["mean"].append(ppo.transition.distribution_params[0].clone())
                told["logp"].append(ppo.transition.actions_log_prob.clone())
                told["value"].append(ppo.transition.values.clone())
                done = ((terminal[t] + timeout[t]) > 0).to(torch.long)
                ppo.process_env_step(seen(obs[t + 1], privileged[t + 1]), reward[t], done, {"time_outs": timeout[t]})
            for name, values in told.items():
                put(at + name, torch.stack([v.reshape(ENVS, -1) for v in values]))
            put(at + "norm_mean", actor.obs_normalizer._mean)
            put(at + "norm_var", actor.obs_normalizer._var)
            ppo.compute_returns(seen(obs[STEPS], privileged[STEPS]))
        ppo.update()
        for name, model in (("actor", actor), ("critic", critic)):
            for l, layer in enumerate(layers(model)):
                put(f"{at}{name}_w{l}", layer.weight.t())
                put(f"{at}{name}_b{l}", layer.bias)
        put(at + "std", actor.distribution.std_param)
        put(at + "lr", torch.tensor([ppo.learning_rate]))
    print("# rsl_rl 5.0.1 on the transitions of kern/tests' lehrer_learns_as_rsl_rl_does: written by tools/referenz/ppo_soll.py")
    for name, values in out.items():
        print(name, " ".join("%.9g" % v for v in values))


if __name__ == "__main__":
    main()
