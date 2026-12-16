// The Cursed Soul - Chapter 1: fake players (NPCs) that look and act like real players.
// They are normal entities with a name tag and a tag "npc_fake", so the rest of the story can find them.
import { world, system } from "@minecraft/server";

const NPC_TAG = "npc_fake";
const NAMES = ["Aarav", "Mira", "Kabir", "Sana"];
const LINES = [
  "Bhai tu kidhar se aaya?",
  "Mujhe bhi ek mythical item mila tha!",
  "Temple ke paas mat jaana, wahan kuch ajeeb hai.",
  "Kya tu real hai?",
];
const WANDER_RANGE = 7;
const SPAWN_ONCE_TAG = "story_npcs_spawned";

// Spawn the fake players near a player the first time they join.
world.afterEvents.playerSpawn.subscribe((ev) => {
  const p = ev.player;
  if (!ev.initialSpawn || p.hasTag(SPAWN_ONCE_TAG)) return;
  p.addTag(SPAWN_ONCE_TAG);
  NAMES.forEach((name, i) => {
    const angle = (i / NAMES.length) * Math.PI * 2;
    const loc = {
      x: p.location.x + Math.cos(angle) * 4,
      y: p.location.y,
      z: p.location.z + Math.sin(angle) * 4,
    };
    try {
      const npc = p.dimension.spawnEntity("minecraft:villager_v2", loc);
      npc.nameTag = name;
      npc.addTag(NPC_TAG);
      npc.addTag(`npc_home_${p.id}`);
    } catch (e) {
      console.warn("NPC spawn failed: " + e);
    }
  });
});

// Keep NPCs wandering near the player who owns them, and never let them stray far.
system.runInterval(() => {
  for (const npc of world.getDimension("overworld").getEntities({ tags: [NPC_TAG] })) {
    if (Math.random() > 0.05) continue; // move only sometimes, so it looks natural
    const home = world.getAllPlayers().find((pl) => npc.hasTag(`npc_home_${pl.id}`));
    if (!home) continue;
    const dx = (Math.random() * 2 - 1) * WANDER_RANGE;
    const dz = (Math.random() * 2 - 1) * WANDER_RANGE;
    const target = { x: home.location.x + dx, y: home.location.y, z: home.location.z + dz };
    npc.teleport(target, { dimension: npc.dimension });
  }
}, 40);

// Fake players answer when someone says their name in chat.
world.beforeEvents.chatSend.subscribe((ev) => {
  const msg = ev.message.toLowerCase();
  const name = NAMES.find((n) => msg.includes(n.toLowerCase()));
  if (!name) return;
  system.runTimeout(() => {
    const line = LINES[Math.floor(Math.random() * LINES.length)];
    world.sendMessage(`<${name}> ${line}`);
  }, 40);
});
