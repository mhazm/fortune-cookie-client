#!/usr/bin/env node
/**
 * Generate Cloudflare R2 hot-update manifest (`plugin/latest.json`) for
 * NismaraTracker.dll + phone-ui (`web-ui.tar.gz`).
 *
 * Usage:
 *   node scripts/generate-plugin-manifest.mjs \
 *     --version 1.0.10-beta \
 *     --min-companion 1.0.10-beta \
 *     --dll ./dist-plugin/NismaraTracker.dll \
 *     --dll-sig ./dist-plugin/NismaraTracker.dll.sig \
 *     --webui ./dist-plugin/web-ui.tar.gz \
 *     --webui-sig ./dist-plugin/web-ui.tar.gz.sig \
 *     --base-url https://releases.nismara.web.id \
 *     --out ./dist-plugin/latest.json \
 *     --notes "Release notes..."
 */

import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";

function parseArgs(argv) {
  const args = {};
  for (let i = 2; i < argv.length; i++) {
    const key = argv[i];
    if (key === "--help" || key === "-h") {
      args.help = "true";
      continue;
    }
    if (!key.startsWith("--")) continue;
    const name = key.slice(2);
    const hasVal = i + 1 < argv.length && !argv[i + 1].startsWith("--");
    const val = hasVal ? argv[++i] : "";
    args[name] = val;
  }
  return args;
}

function sha256Upper(filePath) {
  const hash = crypto.createHash("sha256");
  hash.update(fs.readFileSync(filePath));
  return hash.digest("hex").toUpperCase();
}

function readSig(sigPath) {
  return fs.readFileSync(sigPath, "utf8").trim();
}

const args = parseArgs(process.argv);
if (args.help) {
  console.log(
    "Usage: node scripts/generate-plugin-manifest.mjs --version <ver> --dll <path> --dll-sig <path> [--webui <path> --webui-sig <path>] [--min-companion <ver>] [--base-url <url>] [--out <path>] [--notes <text>]"
  );
  process.exit(0);
}

const version = (args.version || "").trim().replace(/^plugin-v/i, "").replace(/^v/i, "");
const minCompanion = (args["min-companion"] || "").trim().replace(/^v/i, "");
const baseUrl = (args["base-url"] || "https://releases.nismara.web.id").trim().replace(/\/+$/, "");
const dllPath = args.dll ? path.resolve(args.dll) : "";
const dllSigPath = args["dll-sig"] ? path.resolve(args["dll-sig"]) : (dllPath ? `${dllPath}.sig` : "");
const webuiPath = args.webui ? path.resolve(args.webui) : "";
const webuiSigPath = args["webui-sig"]
  ? path.resolve(args["webui-sig"])
  : (webuiPath ? `${webuiPath}.sig` : "");
const outPath = path.resolve(args.out || "./dist-plugin/latest.json");
const rawNotes = (args.notes || "").trim();
const notes =
  rawNotes && rawNotes.toLowerCase() !== "true" && rawNotes.toLowerCase() !== "false"
    ? rawNotes
    : `Pembaruan pelacak dalam game v${version}.`;

if (!version) {
  console.error("ERROR: --version is required (e.g. --version 1.0.10-beta)");
  process.exit(1);
}
if (!dllPath || !fs.existsSync(dllPath)) {
  console.error("ERROR: --dll file not found:", dllPath);
  process.exit(1);
}
if (!dllSigPath || !fs.existsSync(dllSigPath)) {
  console.error("ERROR: --dll-sig signature file not found:", dllSigPath);
  process.exit(1);
}

const manifest = {
  version,
  min_companion_version: minCompanion || null,
  pub_date: new Date().toISOString(),
  notes,
  dll: {
    url: `${baseUrl}/plugin/NismaraTracker.dll?v=${encodeURIComponent(version)}`,
    sha256: sha256Upper(dllPath),
    signature: readSig(dllSigPath),
    size: fs.statSync(dllPath).size,
  },
  web_ui: null,
};

if (webuiPath && fs.existsSync(webuiPath)) {
  if (!webuiSigPath || !fs.existsSync(webuiSigPath)) {
    console.error("ERROR: --webui-sig signature file not found:", webuiSigPath);
    process.exit(1);
  }
  manifest.web_ui = {
    url: `${baseUrl}/plugin/web-ui.tar.gz?v=${encodeURIComponent(version)}`,
    sha256: sha256Upper(webuiPath),
    signature: readSig(webuiSigPath),
    size: fs.statSync(webuiPath).size,
  };
}

fs.mkdirSync(path.dirname(outPath), { recursive: true });
fs.writeFileSync(outPath, JSON.stringify(manifest, null, 2) + "\n", "utf8");
console.log(
  `Generated plugin manifest ${outPath} for v${version} (dll=${manifest.dll.size}B, web_ui=${manifest.web_ui ? manifest.web_ui.size + "B" : "none"})`
);
