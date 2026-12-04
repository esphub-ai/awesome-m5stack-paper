import test from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const repoRoot = resolve(import.meta.dirname, "..");
const readerDir = join(repoRoot, "projects", "sdcard-reader");
const fixtureDir = join(repoRoot, "tests", "fixtures", "sdcard-reader");
const assetsDir = join(readerDir, "reader_assets");

test("sdcard-reader core C/C++ modules pass ASan + UBSan + strict warnings", () => {
  const work = mkdtempSync(join(tmpdir(), "sdcard-reader-asan-"));
  const tinflateObj = join(work, "tinflate.o");
  const testBin = join(work, "test_reader");
  const testDataDir = join(work, "data");
  execFileSync("mkdir", ["-p", testDataDir]);

  const useSanitizers = process.env.EH_NO_SANITIZE !== "1";
  const sanFlags = useSanitizers
    ? ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    : [];

  try {
    execFileSync(
      "cc",
      [
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-g",
        "-O1",
        "-ffunction-sections",
        "-fno-omit-frame-pointer",
        ...sanFlags,
        `-I${readerDir}`,
        "-c",
        join(readerDir, "tinflate.c"),
        "-o",
        tinflateObj,
      ],
      { stdio: "pipe" },
    );

    execFileSync(
      "c++",
      [
        "-std=c++17",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-g",
        "-O1",
        "-ffunction-sections",
        "-fno-omit-frame-pointer",
        ...sanFlags,
        `-I${fixtureDir}`,
        `-I${readerDir}`,
        join(fixtureDir, "test_reader.cpp"),
        join(readerDir, "font.cpp"),
        join(readerDir, "typeset.cpp"),
        join(readerDir, "epub.cpp"),
        join(readerDir, "panel.cpp"),
        tinflateObj,
        "-Wl,--gc-sections",
        "-o",
        testBin,
      ],
      { stdio: "pipe" },
    );

    const detectLeaks = process.platform === "linux" ? ":detect_leaks=1" : "";
    const env = useSanitizers
      ? {
          ...process.env,
          ASAN_OPTIONS: `strict_string_checks=1:abort_on_error=1${detectLeaks}`,
          UBSAN_OPTIONS: "print_stacktrace=1:halt_on_error=1",
        }
      : process.env;

    const out = execFileSync(testBin, [assetsDir, testDataDir], {
      timeout: 15000,
      encoding: "utf8",
      env,
    });
    assert.match(out, /sdcard-reader host sanitizer suite OK/);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
});
