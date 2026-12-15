import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import {
  mkdtemp,
  mkdir,
  readFile,
  readdir,
  rm,
  writeFile,
} from "node:fs/promises";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import test from "node:test";

const root = fileURLToPath(new URL("../", import.meta.url));
const source = await readFile(
  process.env.PBD_TEST_MENU_HEADER ??
    path.join(root, "rpcs3/Emu/PBD/emulator/display/pbd_overlay_controls.h"),
  "utf8",
);
// Compile the real member without booting a game or constructing a rollback session.
const member = source.match(
  /^\tbool emit\(std::string_view action\)\r?\n\t\{[\s\S]*?^\t\}/m,
);
assert.ok(member, "menu emitter is required");

test("a launcher choice is independent of diagnostic output", () => {
  assert.doesNotMatch(member[0], /\bdiagnostic_output\b/);
});

test("the launcher consumes only complete immutable menu choices", async (t) => {
  const { GameOverlayChannel } = await import(
    pathToFileURL(path.resolve(process.env.PBD_TEST_MENU_READER)).href
  );
  const scratch = await mkdtemp(path.join(root, "menu-choice-test-"));
  t.after(() => rm(scratch, { recursive: true, force: true }));
  await writeFile(path.join(scratch, "menu_emit.inc"), member[0]);
  const binary = path.join(scratch, "writer.exe");
  const build = spawnSync(
    "cl.exe",
    [
      "/nologo",
      "/std:c++20",
      "/EHsc",
      "/utf-8",
      "/DNOMINMAX",
      "/D_CRT_SECURE_NO_WARNINGS",
      `/I${root}`,
      `/I${path.join(root, "rpcs3")}`,
      `/I${scratch}`,
      path.join(root, "tools/menu_choice_fixture.cpp"),
      path.join(root, "rpcs3/Emu/PBD/platform/pbd_diagnostic_file.cpp"),
      path.join(root, "rpcs3/Emu/PBD/platform/pbd_environment.cpp"),
      `/Fe:${binary}`,
    ],
    { cwd: scratch, encoding: "utf8" },
  );
  assert.ifError(build.error);
  assert.equal(build.status, 0, build.stdout + build.stderr);

  const generation = 1795220527990074n;
  const event = (serial) => ({
    generation,
    serial,
    action: "confirm",
    selected: 1,
  });
  const name = (serial) => `event-${generation}-${serial}.pbd`;
  async function run(mode, setup) {
    const dir = path.join(scratch, mode);
    await mkdir(dir);
    if (setup) await setup(dir);
    const result = spawnSync(binary, [dir, mode], {
      env: { ...process.env, PBD_ORDINARY_OUTPUT: dir },
      encoding: "utf8",
    });
    assert.ifError(result.error);
    return { code: result.status, dir, reader: GameOverlayChannel.at(dir) };
  }

  await t.test(
    "exhausted diagnostics still deliver the selected row exactly once",
    async () => {
      const { code, reader } = await run("confirm");
      assert.deepEqual(await reader.takeEvents(generation), [event(1n)]);
      assert.deepEqual(await reader.takeEvents(generation), []);
      assert.equal(code, 0);
    },
  );

  await t.test(
    "an interrupted partial write exposes no final filename",
    async () => {
      const { code, dir, reader } = await run("interrupt");
      assert.equal(code, 23);
      assert.equal(
        (await readdir(dir)).some((file) => file.endsWith(".pbd")),
        false,
      );
      assert.deepEqual(await reader.takeEvents(), []);
    },
  );

  await t.test("a short write cleans up its temporary", async () => {
    const { code, dir, reader } = await run("short");
    assert.equal(code, 1);
    assert.deepEqual(await readdir(dir), []);
    assert.deepEqual(await reader.takeEvents(), []);
  });

  await t.test("a failed close never publishes the written bytes", async () => {
    const { code, dir, reader } = await run("close");
    assert.equal(code, 1);
    assert.deepEqual(await readdir(dir), []);
    assert.deepEqual(await reader.takeEvents(), []);
  });

  await t.test("a published serial survives a collision", async () => {
    const prior = `PBD-EVENT-1\ngeneration=${generation}\nserial=1\naction=back\nselected=0\n`;
    const { code, dir, reader } = await run("collision", (dir) =>
      writeFile(path.join(dir, name(1)), prior),
    );
    assert.equal(code, 0);
    assert.equal(await readFile(path.join(dir, name(1)), "utf8"), prior);
    assert.deepEqual(await readdir(dir).then((files) => files.sort()), [
      name(1),
      name(2),
    ]);
    assert.deepEqual(await reader.takeEvents(), [
      { ...event(1n), action: "back", selected: 0 },
      event(2n),
    ]);
  });
});
