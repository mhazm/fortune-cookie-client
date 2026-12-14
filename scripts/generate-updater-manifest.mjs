#!/usr/bin/env node
/**
 * Generate Tauri v2 updater manifest (`latest.json`) and metadata (`version.json`)
 * from collected build artifacts for Cloudflare R2 distribution.
 *
 * Usage:
 *   node scripts/generate-updater-manifest.mjs \
 *     --tag v1.0.5 \
 *     --base-url https://releases.nismara.web.id \
 *     --artifacts-dir ./release-staging \
 *     --out-dir ./release-manifests \
 *     --notes "Release notes..."
 */

import fs from "node:fs";
import path from "node:path";

function parseArgs(argv) {
  const args = {};
  for (let i = 2; i < argv.length; i++) {
    const key = argv[i];
    if (!key.startsWith("--")) continue;
    const name = key.slice(2);
    const hasVal = i + 1 < argv.length && !argv[i + 1].startsWith("--");
    const val = hasVal ? argv[++i] : "";
    args[name] = val;
  }
  return args;
}

function walkFiles(dir) {
  if (!fs.existsSync(dir)) return [];
  const results = [];
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const fullPath = path.join(dir, entry.name);
    if (entry.isDirectory()) {
      results.push(...walkFiles(fullPath));
    } else if (entry.isFile()) {
      results.push(fullPath);
    }
  }
  return results;
}

function readSig(sigPath) {
  return fs.readFileSync(sigPath, "utf8").trim();
}

const args = parseArgs(process.argv);
const tag = (args.tag || "").trim();
const baseUrl = (args["base-url"] || "https://releases.nismara.web.id").trim().replace(/\/+$/, "");
const artifactsDir = path.resolve(args["artifacts-dir"] || "./release-staging");
const outDir = path.resolve(args["out-dir"] || "./release-manifests");
const rawNotes = (args.notes || "").trim();
const notes =
  rawNotes && rawNotes.toLowerCase() !== "true" && rawNotes.toLowerCase() !== "false"
    ? rawNotes
    : `Official Release ${tag} of Nismara Companion & NismaraTracker In-Game Plugin.`;

if (!tag) {
  console.error("ERROR: --tag is required (e.g. --tag v1.0.5)");
  process.exit(1);
}

const version = tag.replace(/^v/i, "");
const pubDate = new Date().toISOString();
const files = walkFiles(artifactsDir);

const findBySuffix = (suffix) =>
  files.find((f) => path.basename(f).toLowerCase().endsWith(suffix.toLowerCase()));

const nsisExe = findBySuffix("-setup.exe");
const nsisSig = nsisExe ? `${nsisExe}.sig` : null;
const msiFile = findBySuffix(".msi");
const msiSig = msiFile ? `${msiFile}.sig` : null;
const appImage = findBySuffix(".appimage");
const appImageSig = appImage ? `${appImage}.sig` : null;
const debFile = findBySuffix(".deb");
const dllFile = files.find((f) => path.basename(f).toLowerCase() === "nismaratracker.dll");

// Single-slot storage: every release REPLACES the files under /latest/ (no per-version folders on R2).
// The `?v=<version>` query makes each release URL unique so Cloudflare never serves a stale cached
// binary whose bytes would not match the signature inside latest.json.
const STABLE_NAMES = {
  setup: "Nismara-Companion-Setup.exe",
  msi: "Nismara-Companion-Setup.msi",
  appimage: "Nismara-Companion.AppImage",
  deb: "Nismara-Companion_amd64.deb",
  dll: "NismaraTracker.dll",
};

const latestUrl = (stableName) =>
  `${baseUrl}/latest/${encodeURIComponent(stableName)}?v=${encodeURIComponent(version)}`;

const urlFor = (filePath) => {
  const lower = path.basename(filePath).toLowerCase();
  if (lower.endsWith("-setup.exe")) return latestUrl(STABLE_NAMES.setup);
  if (lower.endsWith(".msi")) return latestUrl(STABLE_NAMES.msi);
  if (lower.endsWith(".appimage")) return latestUrl(STABLE_NAMES.appimage);
  if (lower.endsWith(".deb")) return latestUrl(STABLE_NAMES.deb);
  if (lower === "nismaratracker.dll") return latestUrl(STABLE_NAMES.dll);
  return latestUrl(path.basename(filePath));
};

const platforms = {};

if (nsisExe && nsisSig && fs.existsSync(nsisSig)) {
  const entry = {
    signature: readSig(nsisSig),
    url: urlFor(nsisExe),
  };
  platforms["windows-x86_64"] = entry;
  platforms["windows-x86_64-nsis"] = entry;
}

if (msiFile && msiSig && fs.existsSync(msiSig)) {
  const entry = {
    signature: readSig(msiSig),
    url: urlFor(msiFile),
  };
  platforms["windows-x86_64-msi"] = entry;
  if (!platforms["windows-x86_64"]) {
    platforms["windows-x86_64"] = entry;
  }
}

if (appImage && appImageSig && fs.existsSync(appImageSig)) {
  const entry = {
    signature: readSig(appImageSig),
    url: urlFor(appImage),
  };
  platforms["linux-x86_64"] = entry;
  platforms["linux-x86_64-appimage"] = entry;
}

if (Object.keys(platforms).length === 0) {
  console.error("ERROR: No signed updater artifacts (.exe.sig / .msi.sig / .AppImage.sig) found in", artifactsDir);
  console.error("Found files:", files.map((f) => path.basename(f)));
  process.exit(1);
}

const latestManifest = {
  version,
  notes,
  pub_date: pubDate,
  platforms,
};

const versionMetadata = {
  version,
  tag,
  pub_date: pubDate,
  notes,
  manifest_url: `${baseUrl}/latest.json`,
  downloads: {
    windows_setup: nsisExe ? urlFor(nsisExe) : null,
    windows_msi: msiFile ? urlFor(msiFile) : null,
    linux_appimage: appImage ? urlFor(appImage) : null,
    linux_deb: debFile ? urlFor(debFile) : null,
    plugin_dll: dllFile ? urlFor(dllFile) : null,
  },
  stable_latest: {
    windows_setup: nsisExe ? `${baseUrl}/latest/${STABLE_NAMES.setup}` : null,
    linux_appimage: appImage ? `${baseUrl}/latest/${STABLE_NAMES.appimage}` : null,
    plugin_dll: dllFile ? `${baseUrl}/latest/${STABLE_NAMES.dll}` : null,
  },
};

fs.mkdirSync(outDir, { recursive: true });
fs.writeFileSync(path.join(outDir, "latest.json"), JSON.stringify(latestManifest, null, 2) + "\n", "utf8");
fs.writeFileSync(path.join(outDir, "version.json"), JSON.stringify(versionMetadata, null, 2) + "\n", "utf8");

console.log(`Generated latest.json & version.json for ${tag} (${Object.keys(platforms).join(", ")})`);
