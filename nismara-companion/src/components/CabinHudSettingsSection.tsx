import { useCallback, useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import {
  Check,
  Columns2,
  Eye,
  Fuel,
  Gauge,
  Keyboard,
  Monitor,
  Move,
  Palette,
  RotateCcw,
  Rows2,
  Volume2,
} from "lucide-react";

export interface HudComponents {
  truckBrandModel: boolean;
  truckFleetOrPlate: boolean;
  truckOdometer: boolean;
  truckDamage: boolean;
  truckGear: boolean;
  truckSpeed: boolean;
  truckCruiseControl: boolean;
  truckRpm: boolean;
  truckRpmBar: boolean;
  truckRetarder: boolean;
  truckAirPressure: boolean;
  truckLiftAxle: boolean;

  fuelSection: boolean;
  fuelVolume: boolean;
  fuelRange: boolean;
  indicatorsSection: boolean;

  trailerDamage: boolean;
  trailerLiftAxle: boolean;

  jobInfo: boolean;
  jobTrackedId: boolean;
  jobMilesType: boolean;
  jobMilesBlink: boolean;
  jobDrivingStyle: boolean;
  jobHardcoreBadge: boolean;
  jobCargo: boolean;
  jobCargoMass: boolean;
  jobCargoPrice: boolean;
  jobCargoDamage: boolean;
  jobRoute: boolean;
  jobLoggedDistance: boolean;
  jobDeliveryRemaining: boolean;
  jobFuelEconomy: boolean;

  navSection: boolean;
  navRemainingDistance: boolean;
  navRemainingTime: boolean;
  navRealEta: boolean;
  navSpeedLimit: boolean;
  restGameTime: boolean;
  restRealTime: boolean;

  mpServer: boolean;
  recordingStatus: boolean;
  radioStatus: boolean;
  realClock: boolean;
  gameClock: boolean;
}

export type HudLayoutMode = "full_top" | "full_bottom" | "horizontal" | "vertical";
export type HudBarAlign = "center" | "spread" | "left";

export interface HudSettings {
  version: number;
  enabled: boolean;
  layout: HudLayoutMode;
  barAlign: HudBarAlign;
  theme: string;
  bgColor: string;
  textColor: string;
  accentColor: string;
  opacity: number;
  scale: number;
  boxWidth: number;
  posX: number;
  posY: number;
  toggleHotkeyVk: number;
  toggleHotkeyMod: number;
  editHotkeyVk: number;
  editHotkeyMod: number;
  showSectionTitles: boolean;
  speedLimitAlertEnabled: boolean;
  speedLimitToleranceKmh: number;
  components: HudComponents;
}

const DEFAULT_HUD_SETTINGS: HudSettings = {
  version: 1,
  enabled: true,
  layout: "full_top",
  barAlign: "center",
  theme: "nismara_dark",
  bgColor: "#090D16",
  textColor: "#F8FAFC",
  accentColor: "#38BDF8",
  opacity: 78,
  scale: 1.0,
  boxWidth: 0,
  posX: 0.5,
  posY: 0.015,
  toggleHotkeyVk: 65, // Alt + A
  toggleHotkeyMod: 2,
  editHotkeyVk: 65, // Alt + Shift + A
  editHotkeyMod: 6,
  showSectionTitles: true,
  speedLimitAlertEnabled: false,
  speedLimitToleranceKmh: 5,
  components: {
    truckBrandModel: false,
    truckFleetOrPlate: true,
    truckOdometer: false,
    truckDamage: true,
    truckGear: true,
    truckSpeed: true,
    truckCruiseControl: true,
    truckRpm: false,
    truckRpmBar: false,
    truckRetarder: false,
    truckAirPressure: false,
    truckLiftAxle: false,
    fuelSection: true,
    fuelVolume: true,
    fuelRange: true,
    indicatorsSection: false,
    trailerDamage: true,
    trailerLiftAxle: false,
    jobInfo: true,
    jobTrackedId: false,
    jobMilesType: true,
    jobMilesBlink: true,
    jobDrivingStyle: true,
    jobHardcoreBadge: true,
    jobCargo: true,
    jobCargoMass: true,
    jobCargoPrice: true,
    jobCargoDamage: true,
    jobRoute: true,
    jobLoggedDistance: true,
    jobDeliveryRemaining: false,
    jobFuelEconomy: false,
    navSection: true,
    navRemainingDistance: true,
    navRemainingTime: false,
    navRealEta: true,
    navSpeedLimit: true,
    restGameTime: false,
    restRealTime: true,
    mpServer: true,
    recordingStatus: true,
    radioStatus: true,
    realClock: true,
    gameClock: false,
  },
};

const THEME_PRESETS = [
  {
    id: "nismara_dark",
    name: "Nismara Dark",
    bgColor: "#090D16",
    textColor: "#F8FAFC",
    accentColor: "#38BDF8",
  },
  {
    id: "midnight_glass",
    name: "Midnight Indigo",
    bgColor: "#0F172A",
    textColor: "#F1F5F9",
    accentColor: "#818CF8",
  },
  {
    id: "racing_carbon",
    name: "Karbon Emas",
    bgColor: "#0B0B0F",
    textColor: "#FAFAFA",
    accentColor: "#F59E0B",
  },
  {
    id: "high_contrast",
    name: "Kontras Tinggi",
    bgColor: "#000000",
    textColor: "#FFFFFF",
    accentColor: "#22C55E",
  },
];

function formatHotkeyLabel(vk: number, mod: number): string {
  let prefix = "";
  if (mod & 1) prefix += "Ctrl + ";
  if (mod & 2) prefix += "Alt + ";
  if (mod & 4) prefix += "Shift + ";

  if (vk >= 112 && vk <= 135) return `${prefix}F${vk - 111}`;
  if (vk >= 65 && vk <= 90) return `${prefix}${String.fromCharCode(vk)}`;
  if (vk >= 48 && vk <= 57) return `${prefix}${String.fromCharCode(vk)}`;
  if (vk >= 96 && vk <= 105) return `${prefix}Numpad ${vk - 96}`;

  const special: Record<number, string> = {
    9: "Tab",
    19: "Pause",
    32: "Spasi",
    33: "Page Up",
    34: "Page Down",
    35: "End",
    36: "Home",
    45: "Insert",
    46: "Delete",
    192: "`",
  };
  return `${prefix}${special[vk] || `Tombol ${vk}`}`;
}

function browserKeyToVk(e: KeyboardEvent): number | null {
  if (e.code.startsWith("F") && /^F\d{1,2}$/.test(e.code)) {
    const num = Number(e.code.slice(1));
    if (num >= 1 && num <= 24) return 111 + num;
  }
  if (e.code.startsWith("Key") && e.code.length === 4) {
    return e.code.charCodeAt(3);
  }
  if (e.code.startsWith("Digit") && e.code.length === 6) {
    return e.code.charCodeAt(5);
  }
  if (e.code.startsWith("Numpad") && e.code.length === 7 && /\d/.test(e.code[6])) {
    return 96 + Number(e.code[6]);
  }
  const map: Record<string, number> = {
    Tab: 9,
    Pause: 19,
    Space: 32,
    PageUp: 33,
    PageDown: 34,
    End: 35,
    Home: 36,
    Insert: 45,
    Delete: 46,
    Backquote: 192,
  };
  return map[e.code] ?? null;
}

function hexToRgba(hex: string, opacityPct: number): string {
  const clean = hex.replace("#", "");
  if (clean.length !== 6) return `rgba(9, 13, 22, ${opacityPct / 100})`;
  const r = parseInt(clean.slice(0, 2), 16);
  const g = parseInt(clean.slice(2, 4), 16);
  const b = parseInt(clean.slice(4, 6), 16);
  return `rgba(${r}, ${g}, ${b}, ${(opacityPct / 100).toFixed(2)})`;
}

interface Props {
  onNotify: (msg: string, isError?: boolean) => void;
}

export function CabinHudSettingsSection({ onNotify }: Props) {
  const [settings, setSettings] = useState<HudSettings>(DEFAULT_HUD_SETTINGS);
  const [loading, setLoading] = useState(true);
  const [saveState, setSaveState] = useState<"idle" | "saving" | "saved">("idle");
  const [capturingKey, setCapturingKey] = useState<"toggle" | "edit" | null>(null);
  const [previewCooldown, setPreviewCooldown] = useState(false);

  const saveTimerRef = useRef<number | null>(null);

  useEffect(() => {
    invoke<HudSettings>("get_hud_settings")
      .then((res) => {
        if (res && typeof res === "object") {
          setSettings({
            ...DEFAULT_HUD_SETTINGS,
            ...res,
            components: {
              ...DEFAULT_HUD_SETTINGS.components,
              ...(res.components || {}),
            },
          });
        }
      })
      .catch((err) => {
        console.warn("[CabinHud] Failed to load settings:", err);
      })
      .finally(() => setLoading(false));
  }, []);

  const persistSettings = useCallback(
    (next: HudSettings) => {
      setSettings(next);
      setSaveState("saving");
      if (saveTimerRef.current) {
        window.clearTimeout(saveTimerRef.current);
      }
      saveTimerRef.current = window.setTimeout(() => {
        invoke<HudSettings>("save_hud_settings", { settings: next })
          .then(() => {
            setSaveState("saved");
            window.setTimeout(() => setSaveState("idle"), 1600);
          })
          .catch((err) => {
            setSaveState("idle");
            onNotify(String(err || "Gagal menyimpan pengaturan HUD Kabin."), true);
          });
      }, 180);
    },
    [onNotify]
  );

  const updateRoot = useCallback(
    <K extends keyof HudSettings>(key: K, value: HudSettings[K]) => {
      persistSettings({ ...settings, [key]: value });
    },
    [persistSettings, settings]
  );

  const updateComponent = useCallback(
    <K extends keyof HudComponents>(key: K, value: boolean) => {
      persistSettings({
        ...settings,
        components: {
          ...settings.components,
          [key]: value,
        },
      });
    },
    [persistSettings, settings]
  );

  const applyThemePreset = (preset: (typeof THEME_PRESETS)[number]) => {
    persistSettings({
      ...settings,
      theme: preset.id,
      bgColor: preset.bgColor,
      textColor: preset.textColor,
      accentColor: preset.accentColor,
    });
  };

  const handleReset = async () => {
    try {
      const fresh = await invoke<HudSettings>("reset_hud_settings");
      setSettings(fresh);
      onNotify("Pengaturan HUD Kabin dikembalikan ke bawaan.");
    } catch (err) {
      onNotify(String(err || "Gagal mereset pengaturan HUD."), true);
    }
  };

  useEffect(() => {
    if (!capturingKey) return;
    const onKeyDown = (e: KeyboardEvent) => {
      e.preventDefault();
      e.stopPropagation();
      if (e.code === "Escape") {
        setCapturingKey(null);
        return;
      }
      if (
        ["ControlLeft", "ControlRight", "AltLeft", "AltRight", "ShiftLeft", "ShiftRight", "MetaLeft", "MetaRight"].includes(
          e.code
        )
      ) {
        return;
      }
      const vk = browserKeyToVk(e);
      if (!vk) return;
      const mod = (e.ctrlKey ? 1 : 0) | (e.altKey ? 2 : 0) | (e.shiftKey ? 4 : 0);
      if (capturingKey === "toggle") {
        persistSettings({ ...settings, toggleHotkeyVk: vk, toggleHotkeyMod: mod });
      } else {
        persistSettings({ ...settings, editHotkeyVk: vk, editHotkeyMod: mod });
      }
      setCapturingKey(null);
      onNotify(`Tombol pintasan diubah ke ${formatHotkeyLabel(vk, mod)}.`);
    };
    window.addEventListener("keydown", onKeyDown, true);
    return () => window.removeEventListener("keydown", onKeyDown, true);
  }, [capturingKey, onNotify, persistSettings, settings]);

  const c = settings.components;

  const ToggleRow = ({
    label,
    checked,
    onChange,
    hint,
  }: {
    label: string;
    checked: boolean;
    onChange: (v: boolean) => void;
    hint?: string;
  }) => (
    <button
      type="button"
      onClick={() => onChange(!checked)}
      className="flex items-center justify-between gap-3 px-3 py-2 rounded-xl bg-slate-950/60 hover:bg-slate-900/90 border border-slate-800/80 transition-colors text-left cursor-pointer"
    >
      <div className="min-w-0">
        <div className="text-xs font-medium text-slate-200">{label}</div>
        {hint && <div className="text-[10px] text-slate-400 mt-0.5">{hint}</div>}
      </div>
      <span
        className={`relative inline-flex h-5 w-9 shrink-0 items-center rounded-full transition-colors ${
          checked ? "bg-emerald-500" : "bg-slate-700"
        }`}
      >
        <span
          className={`inline-block h-3.5 w-3.5 transform rounded-full bg-white transition-transform ${
            checked ? "translate-x-4.5" : "translate-x-1"
          }`}
        />
      </span>
    </button>
  );

  if (loading) {
    return (
      <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 text-xs text-slate-400">
        Memuat pengaturan HUD Kabin...
      </div>
    );
  }

  return (
    <div className="space-y-6">
      {/* HEADER + MASTER SWITCH + LIVE PREVIEW */}
      <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-5">
        <div className="flex flex-wrap items-center justify-between gap-3">
          <div>
            <div className="flex items-center gap-2.5">
              <Monitor className="w-5 h-5 text-sky-400" />
              <h3 className="text-sm font-bold text-slate-100 uppercase tracking-wider">
                HUD Kabin In-Game
              </h3>
              {saveState === "saved" && (
                <span className="px-2 py-0.5 rounded-full text-[10px] font-bold bg-emerald-500/15 text-emerald-300 border border-emerald-500/30 flex items-center gap-1">
                  <Check className="w-3 h-3" /> Tersimpan
                </span>
              )}
            </div>
            <p className="text-xs text-slate-400 mt-1">
              Tampilkan kecepatan, status Real Miles, gaya mengemudi, sisa istirahat, dan navigasi langsung di layar kabin. Perubahan langsung aktif di dalam game.
            </p>
          </div>

          <div className="flex items-center gap-3">
            <button
              type="button"
              onClick={handleReset}
              className="px-3 py-1.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-300 text-xs font-semibold flex items-center gap-1.5 transition-all cursor-pointer"
            >
              <RotateCcw className="w-3.5 h-3.5" />
              <span>Reset Bawaan</span>
            </button>
            <button
              type="button"
              role="switch"
              aria-checked={settings.enabled}
              onClick={() => updateRoot("enabled", !settings.enabled)}
              className={`px-3.5 py-1.5 rounded-xl text-xs font-bold flex items-center gap-2 transition-all cursor-pointer border ${
                settings.enabled
                  ? "bg-sky-500/20 text-sky-300 border-sky-500/40"
                  : "bg-slate-800 text-slate-400 border-slate-700"
              }`}
            >
              <span
                className={`w-2 h-2 rounded-full ${
                  settings.enabled ? "bg-emerald-400" : "bg-slate-500"
                }`}
              />
              <span>{settings.enabled ? "HUD Aktif" : "HUD Nonaktif"}</span>
            </button>
          </div>
        </div>

        {/* LIVE PREVIEW CANVAS */}
        <div className="rounded-2xl border border-slate-800 bg-gradient-to-b from-slate-950 via-slate-900 to-slate-950 p-4 space-y-3 overflow-hidden">
          <div className="flex flex-wrap items-center justify-between gap-2 text-[11px] text-slate-400">
            <span className="flex items-center gap-1.5 font-semibold">
              <Eye className="w-3.5 h-3.5 text-sky-400" />
              Pratinjau Langsung (
              {settings.layout === "full_top"
                ? "Bar Penuh Atas"
                : settings.layout === "full_bottom"
                ? "Bar Penuh Bawah"
                : settings.layout === "horizontal"
                ? "Kotak Horizontal"
                : "Kotak Vertikal"}
              )
            </span>
            <button
              type="button"
              onClick={() => setPreviewCooldown((p) => !p)}
              className={`px-2.5 py-1 rounded-lg text-[10px] font-semibold border transition-colors cursor-pointer ${
                previewCooldown
                  ? "bg-amber-500/20 text-amber-300 border-amber-500/40"
                  : "bg-slate-800 text-slate-300 border-slate-700 hover:bg-slate-700"
              }`}
            >
              {previewCooldown ? "Simulasi: Cooldown & Wajib Istirahat" : "Simulasi: Normal (Real Miles)"}
            </button>
          </div>

          <div
            className={`min-h-[124px] rounded-xl bg-slate-950/90 border border-slate-800/70 flex overflow-hidden ${
              settings.layout === "full_top"
                ? "items-start"
                : settings.layout === "full_bottom"
                ? "items-end"
                : "items-center justify-center p-3"
            }`}
          >
            {!settings.enabled ? (
              <div className="w-full py-8 text-center text-xs text-slate-500 italic">
                HUD Kabin sedang dimatikan. Aktifkan atau tekan {formatHotkeyLabel(settings.toggleHotkeyVk, settings.toggleHotkeyMod)} di dalam game.
              </div>
            ) : settings.layout !== "vertical" ? (
              <div
                style={{
                  backgroundColor: hexToRgba(settings.bgColor, settings.opacity),
                  color: settings.textColor,
                  borderColor: `${settings.accentColor}66`,
                  width:
                    settings.layout === "full_top" || settings.layout === "full_bottom"
                      ? "100%"
                      : settings.boxWidth > 0
                      ? `${Math.min(720, Math.max(280, Math.round(settings.boxWidth * 0.65)))}px`
                      : undefined,
                }}
                className={`px-3.5 py-2.5 shadow-xl space-y-1.5 text-[11px] font-medium ${
                  settings.layout === "full_top"
                    ? "border-b"
                    : settings.layout === "full_bottom"
                    ? "border-t"
                    : "rounded-xl border max-w-full"
                }`}
              >
                {/* Row 1 */}
                <div
                  className={`flex flex-wrap items-center gap-x-2.5 gap-y-1 ${
                    settings.layout === "full_top" || settings.layout === "full_bottom"
                      ? settings.barAlign === "left"
                        ? "justify-start"
                        : settings.barAlign === "spread"
                        ? "justify-between"
                        : "justify-center"
                      : "justify-center"
                  }`}
                >
                  {c.recordingStatus && (
                    <span className="px-1.5 py-0.5 rounded bg-red-600/25 border border-red-400/50 text-red-100 text-[10px] font-bold inline-flex items-center gap-1">
                      <span className="w-1.5 h-1.5 rounded-full bg-red-400 animate-pulse" />
                      REC
                    </span>
                  )}
                  {c.truckFleetOrPlate && (
                    <span
                      style={{
                        color: settings.accentColor,
                        backgroundColor: `${settings.accentColor}26`,
                        borderColor: `${settings.accentColor}55`,
                      }}
                      className="px-1.5 py-0.5 rounded border text-[10px] font-bold"
                    >
                      NL-074
                    </span>
                  )}
                  {c.truckBrandModel && <span>Scania S 580</span>}
                  {c.truckSpeed && (
                    <span className={`inline-flex items-center gap-1.5 ${previewCooldown ? "text-rose-400 font-bold" : "font-bold"}`}>
                      <span>{previewCooldown ? "106 km/h" : "82 km/h"}</span>
                      {c.truckCruiseControl && (
                        <span className="inline-flex items-center gap-0.5 text-emerald-400 font-semibold">
                          <Gauge className="w-3 h-3" />
                          <span>85</span>
                        </span>
                      )}
                    </span>
                  )}
                  {c.navSection && c.navSpeedLimit && (
                    <span
                      className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${
                        previewCooldown
                          ? "bg-red-600/80 text-white animate-pulse"
                          : "bg-amber-500/20 text-amber-300"
                      }`}
                    >
                      Limit 80
                    </span>
                  )}
                  {c.truckGear && (
                    <span style={{ color: settings.accentColor }} className="font-bold">
                      Gear D12
                    </span>
                  )}
                  {c.truckRpm && <span className="opacity-75">1280 RPM</span>}
                  {c.fuelSection && (c.fuelVolume || c.fuelRange) && (
                    <span className="inline-flex items-center gap-1">
                      <Fuel className="w-3 h-3 text-emerald-400" />
                      <span>
                        {c.fuelVolume ? "640L" : ""}
                        {c.fuelVolume && c.fuelRange ? " (1420 km)" : c.fuelRange ? "1420 km" : ""}
                      </span>
                    </span>
                  )}
                  {c.truckDamage && <span className="text-emerald-400">Truck 0%</span>}
                  {c.trailerDamage && <span className="text-emerald-400">Trailer 0%</span>}
                  {c.indicatorsSection && (
                    <span className="inline-flex items-center gap-1 px-1.5 py-0.5 rounded bg-white/5 font-mono text-[9px]">
                      <span className="text-emerald-400">◀</span>
                      <span className="opacity-25">▶</span>
                      <span className="text-emerald-400">≡D</span>
                      <span className="opacity-25">◉</span>
                      <span className="px-1 rounded border border-white/15 opacity-30">P</span>
                      <span className="px-1 rounded border border-white/15 opacity-30">DL</span>
                    </span>
                  )}
                  {c.mpServer && <span className="opacity-70">TruckersMP</span>}
                  {c.radioStatus && <span className="text-emerald-400">Radio: Ch-1</span>}
                  {c.realClock && <span className="opacity-70">20:15</span>}
                  {c.gameClock && <span className="opacity-70">Game Rab 14:20</span>}
                </div>

                {c.truckRpmBar && (
                  <div className="w-full h-1 rounded-full bg-white/10 overflow-hidden">
                    <div
                      style={{ backgroundColor: settings.accentColor, width: "54%" }}
                      className="h-full rounded-full"
                    />
                  </div>
                )}

                {/* Row 2 */}
                {(c.jobInfo || c.navSection || c.restGameTime || c.restRealTime) && (
                  <div
                    className={`flex flex-wrap items-center gap-x-2.5 gap-y-1 border-t border-white/10 pt-1 ${
                      settings.layout === "full_top" || settings.layout === "full_bottom"
                        ? settings.barAlign === "left"
                          ? "justify-start"
                          : settings.barAlign === "spread"
                          ? "justify-between"
                          : "justify-center"
                        : "justify-center"
                    }`}
                  >
                    {c.jobInfo && c.jobMilesType && (
                      <span
                        className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${
                          previewCooldown
                            ? `bg-amber-500/30 text-amber-300 ${c.jobMilesBlink ? "animate-pulse" : ""}`
                            : "bg-emerald-500/20 text-emerald-300"
                        }`}
                      >
                        {previewCooldown ? "Cooldown 14s" : "Real Miles"}
                      </span>
                    )}
                    {c.jobInfo && c.jobHardcoreBadge && (
                      <span className="px-1.5 py-0.5 rounded bg-emerald-500/20 text-emerald-300 text-[10px] font-bold">
                        Hardcore
                      </span>
                    )}
                    {c.jobInfo && c.jobDrivingStyle && (
                      <span className="px-1.5 py-0.5 rounded bg-sky-500/20 text-sky-300 text-[10px] font-bold">
                        Style S (97)
                      </span>
                    )}
                    {c.jobInfo && c.jobRoute && <span>Berlin → Warszawa</span>}
                    {c.jobInfo && c.jobCargo && (
                      <span className="opacity-80">
                        Medical Equipment{c.jobCargoMass ? " (18t)" : ""}
                      </span>
                    )}
                    {c.jobInfo && c.jobCargoPrice && (
                      <span className="text-amber-300 font-semibold">1.85 NC/km (~1036 NC)</span>
                    )}
                    {c.jobInfo && c.jobCargoDamage && <span className="text-emerald-400">Cargo 0%</span>}
                    {c.jobInfo && c.jobLoggedDistance && (
                      <span style={{ color: settings.accentColor }}>Done 245 km</span>
                    )}
                    {c.navSection && c.navRemainingDistance && <span>Left 315 km</span>}
                    {c.navSection && (c.navRemainingTime || c.navRealEta) && (
                      <span style={{ color: settings.accentColor }}>
                        {c.navRemainingTime && c.navRealEta
                          ? "ETA ~14m (4h 15m)"
                          : c.navRealEta
                          ? "ETA ~14m"
                          : "ETA 4h 15m"}
                      </span>
                    )}
                    {(c.restGameTime || c.restRealTime) &&
                      (previewCooldown ? (
                        <span className="px-1.5 py-0.5 rounded bg-red-600/80 text-white text-[10px] font-bold animate-pulse">
                          REST NOW (+3m)
                        </span>
                      ) : (
                        <span className="opacity-80">
                          Rest{" "}
                          {c.restGameTime && c.restRealTime
                            ? "~23m (7h 20m)"
                            : c.restRealTime
                            ? "~23m"
                            : "7h 20m"}
                        </span>
                      ))}
                  </div>
                )}
              </div>
            ) : (
              <div
                style={{
                  backgroundColor: hexToRgba(settings.bgColor, settings.opacity),
                  color: settings.textColor,
                  borderColor: `${settings.accentColor}4D`,
                  width: settings.boxWidth > 0 ? `${Math.min(360, Math.max(220, settings.boxWidth))}px` : "260px",
                }}
                className="rounded-xl border p-3 shadow-xl text-[11px] space-y-2"
              >
                <div className="flex items-center justify-between">
                  <div className="flex items-center gap-1.5">
                    {c.truckFleetOrPlate && (
                      <span
                        style={{ color: settings.accentColor, backgroundColor: `${settings.accentColor}24` }}
                        className="px-1.5 py-0.5 rounded text-[10px] font-bold"
                      >
                        NL-074
                      </span>
                    )}
                    {c.recordingStatus && (
                      <span className="px-1.5 py-0.5 rounded bg-red-600/25 border border-red-400/50 text-red-100 text-[10px] font-bold inline-flex items-center gap-1">
                        <span className="w-1.5 h-1.5 rounded-full bg-red-400 animate-pulse" />
                        Merekam
                      </span>
                    )}
                  </div>
                  {c.realClock && <span className="opacity-70 text-[10px]">20:15</span>}
                </div>

                {settings.showSectionTitles && (
                  <div style={{ color: settings.accentColor }} className="text-[10px] font-bold border-b border-white/10 pb-0.5">
                    TRUK
                  </div>
                )}
                <div className="space-y-0.5">
                  {c.truckSpeed && (
                    <div className="flex justify-between">
                      <span className="opacity-70">Kecepatan</span>
                      <span className={previewCooldown ? "text-rose-400 font-bold" : "font-bold"}>
                        {previewCooldown ? "106 km/h" : "82 km/h"}
                      </span>
                    </div>
                  )}
                  {c.truckGear && (
                    <div className="flex justify-between">
                      <span className="opacity-70">Gigi</span>
                      <span style={{ color: settings.accentColor }} className="font-bold">D12</span>
                    </div>
                  )}
                  {c.fuelSection && (
                    <div className="flex justify-between">
                      <span className="opacity-70">Bahan Bakar</span>
                      <span>640L (1420 km)</span>
                    </div>
                  )}
                </div>

                {c.jobInfo && (
                  <>
                    {settings.showSectionTitles && (
                      <div style={{ color: settings.accentColor }} className="text-[10px] font-bold border-b border-white/10 pb-0.5">
                        PEKERJAAN
                      </div>
                    )}
                    <div className="flex flex-wrap gap-1.5">
                      {c.jobMilesType && (
                        <span
                          className={`px-1.5 py-0.5 rounded text-[10px] font-bold ${
                            previewCooldown
                              ? "bg-amber-500/30 text-amber-300 animate-pulse"
                              : "bg-emerald-500/20 text-emerald-300"
                          }`}
                        >
                          {previewCooldown ? "Cooldown 14 dtk" : "Real Miles"}
                        </span>
                      )}
                      {c.jobHardcoreBadge && (
                        <span className="px-1.5 py-0.5 rounded bg-emerald-500/20 text-emerald-300 text-[10px] font-bold">
                          Hardcore
                        </span>
                      )}
                    </div>
                    {c.jobDrivingStyle && (
                      <div className="flex justify-between">
                        <span className="opacity-70">Gaya Mengemudi</span>
                        <span className="text-emerald-400 font-semibold">S (97) - Sangat Halus</span>
                      </div>
                    )}
                    {c.jobRoute && (
                      <div className="flex justify-between">
                        <span className="opacity-70">Rute</span>
                        <span>Berlin → Warszawa</span>
                      </div>
                    )}
                  </>
                )}

                {(c.navSection || c.restRealTime || c.restGameTime) && (
                  <>
                    {settings.showSectionTitles && (
                      <div style={{ color: settings.accentColor }} className="text-[10px] font-bold border-b border-white/10 pb-0.5">
                        NAVIGASI &amp; ISTIRAHAT
                      </div>
                    )}
                    {c.navSection && c.navSpeedLimit && (
                      <div className="flex justify-between">
                        <span className="opacity-70">Batas Kecepatan</span>
                        <span className={previewCooldown ? "text-rose-400 font-bold" : "text-amber-300"}>80 km/h</span>
                      </div>
                    )}
                    {c.navSection && c.navRemainingDistance && (
                      <div className="flex justify-between">
                        <span className="opacity-70">Sisa Jarak</span>
                        <span>315 km</span>
                      </div>
                    )}
                    {(c.restRealTime || c.restGameTime) && (
                      <div className="flex justify-between">
                        <span className="opacity-70">
                          {previewCooldown ? "Wajib Istirahat" : "Sisa Istirahat"}
                        </span>
                        <span
                          className={previewCooldown ? "text-rose-400 font-bold" : ""}
                          style={previewCooldown ? undefined : { color: settings.accentColor }}
                        >
                          {previewCooldown
                            ? "+3m"
                            : c.restGameTime && c.restRealTime
                            ? "~23m (7h 20m)"
                            : c.restRealTime
                            ? "~23m"
                            : "7h 20m"}
                        </span>
                      </div>
                    )}
                  </>
                )}
              </div>
            )}
          </div>
        </div>
      </div>

      {/* APPEARANCE, LAYOUT, HOTKEYS */}
      <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-5">
        <div className="flex items-center gap-2.5">
          <Palette className="w-5 h-5 text-sky-400" />
          <h3 className="text-sm font-bold text-slate-100 uppercase tracking-wider">
            Tampilan, Tata Letak &amp; Tombol Pintasan
          </h3>
        </div>

        {/* Layout Mode + Theme Presets */}
        <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
          <div className="space-y-2">
            <label className="text-xs font-semibold text-slate-300">Mode Tata Letak</label>
            <div className="grid grid-cols-2 gap-2">
              {[
                { id: "full_top" as const, label: "Bar Penuh (Atas)", icon: Rows2 },
                { id: "full_bottom" as const, label: "Bar Penuh (Bawah)", icon: Rows2 },
                { id: "horizontal" as const, label: "Kotak Horizontal", icon: Monitor },
                { id: "vertical" as const, label: "Kotak Vertikal", icon: Columns2 },
              ].map((m) => {
                const Icon = m.icon;
                return (
                  <button
                    key={m.id}
                    type="button"
                    onClick={() => updateRoot("layout", m.id)}
                    className={`px-3 py-2 rounded-xl border text-xs font-bold flex items-center justify-center gap-1.5 transition-all cursor-pointer ${
                      settings.layout === m.id
                        ? "bg-sky-500/20 text-sky-300 border-sky-500/50"
                        : "bg-slate-950/70 text-slate-400 border-slate-800 hover:bg-slate-800"
                    }`}
                  >
                    <Icon className="w-3.5 h-3.5 shrink-0" />
                    <span className="truncate">{m.label}</span>
                  </button>
                );
              })}
            </div>
          </div>

          <div className="space-y-2">
            <label className="text-xs font-semibold text-slate-300">Tema Cepat</label>
            <div className="grid grid-cols-2 gap-2">
              {THEME_PRESETS.map((preset) => (
                <button
                  key={preset.id}
                  type="button"
                  onClick={() => applyThemePreset(preset)}
                  className={`px-3 py-2 rounded-xl border text-xs font-semibold flex items-center gap-2 transition-all cursor-pointer ${
                    settings.theme === preset.id
                      ? "bg-slate-800 text-white border-sky-500/50"
                      : "bg-slate-950/70 text-slate-400 border-slate-800 hover:bg-slate-800"
                  }`}
                >
                  <span
                    style={{ backgroundColor: preset.accentColor }}
                    className="w-3 h-3 rounded-full shrink-0"
                  />
                  <span className="truncate">{preset.name}</span>
                </button>
              ))}
            </div>
          </div>
        </div>

        {/* Full-Width Bar Alignment Control */}
        {(settings.layout === "full_top" || settings.layout === "full_bottom") && (
          <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 space-y-2.5">
            <div className="flex flex-wrap items-center justify-between gap-2 text-xs">
              <span className="font-semibold text-slate-300">Perataan Isi Bar Penuh</span>
              <span className="text-[11px] text-slate-400">
                Bisa juga diganti langsung saat mode atur di dalam game
              </span>
            </div>
            <div className="grid grid-cols-3 gap-2">
              {[
                { id: "center" as const, label: "Rata Tengah" },
                { id: "spread" as const, label: "Sebar Kiri-Tengah-Kanan" },
                { id: "left" as const, label: "Rata Kiri" },
              ].map((opt) => (
                <button
                  key={opt.id}
                  type="button"
                  onClick={() => updateRoot("barAlign", opt.id)}
                  className={`px-3 py-2 rounded-xl border text-xs font-bold transition-all cursor-pointer ${
                    settings.barAlign === opt.id
                      ? "bg-sky-500/20 text-sky-300 border-sky-500/50"
                      : "bg-slate-900/70 text-slate-400 border-slate-800 hover:bg-slate-800"
                  }`}
                >
                  {opt.label}
                </button>
              ))}
            </div>
          </div>
        )}

        {/* Box Width Control (Only for Boxed Horizontal / Vertical modes) */}
        {(settings.layout === "horizontal" || settings.layout === "vertical") && (
          <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 space-y-2.5">
            <div className="flex flex-wrap items-center justify-between gap-2 text-xs">
              <span className="font-semibold text-slate-300">
                Lebar Kotak ({settings.layout === "horizontal" ? "Horizontal" : "Vertikal"})
              </span>
              <div className="flex items-center gap-2">
                <span className="font-mono text-sky-400 font-bold">
                  {settings.boxWidth <= 0 ? "Otomatis" : `${settings.boxWidth} px`}
                </span>
                {settings.boxWidth > 0 && (
                  <button
                    type="button"
                    onClick={() => updateRoot("boxWidth", 0)}
                    className="px-2 py-0.5 rounded-md bg-slate-800 hover:bg-slate-700 text-[10px] font-semibold text-slate-300 cursor-pointer"
                  >
                    Otomatis
                  </button>
                )}
              </div>
            </div>
            <input
              type="range"
              min={settings.layout === "vertical" ? 220 : 360}
              max={settings.layout === "vertical" ? 480 : 1400}
              step={20}
              value={
                settings.boxWidth > 0
                  ? settings.boxWidth
                  : settings.layout === "vertical"
                  ? 268
                  : 820
              }
              onChange={(e) => updateRoot("boxWidth", Number(e.target.value))}
              className="w-full accent-sky-500 cursor-pointer"
            />
            <p className="text-[11px] text-slate-400">
              Lebar kotak juga bisa ditarik langsung di dalam game saat menekan {formatHotkeyLabel(settings.editHotkeyVk, settings.editHotkeyMod)}.
            </p>
          </div>
        )}

        {/* Colors */}
        <div className="grid grid-cols-1 sm:grid-cols-3 gap-4">
          {[
            { label: "Warna Latar", key: "bgColor" as const },
            { label: "Warna Teks", key: "textColor" as const },
            { label: "Warna Aksen", key: "accentColor" as const },
          ].map((col) => (
            <div key={col.key} className="space-y-1.5">
              <label className="text-xs font-semibold text-slate-300">{col.label}</label>
              <div className="flex items-center gap-2 px-3 py-2 rounded-xl bg-slate-950/70 border border-slate-800">
                <input
                  type="color"
                  value={settings[col.key]}
                  onChange={(e) =>
                    persistSettings({
                      ...settings,
                      theme: "custom",
                      [col.key]: e.target.value.toUpperCase(),
                    })
                  }
                  className="w-6 h-6 rounded border-0 bg-transparent cursor-pointer"
                />
                <span className="text-xs font-mono text-slate-200">{settings[col.key]}</span>
              </div>
            </div>
          ))}
        </div>

        {/* Opacity & Scale Sliders */}
        <div className="grid grid-cols-1 md:grid-cols-2 gap-5 pt-1">
          <div className="space-y-2">
            <div className="flex justify-between text-xs">
              <span className="font-semibold text-slate-300">Transparansi Latar</span>
              <span className="font-mono text-sky-400 font-bold">{settings.opacity}%</span>
            </div>
            <input
              type="range"
              min={20}
              max={100}
              value={settings.opacity}
              onChange={(e) => updateRoot("opacity", Number(e.target.value))}
              className="w-full accent-sky-500 cursor-pointer"
            />
          </div>

          <div className="space-y-2">
            <div className="flex justify-between text-xs">
              <span className="font-semibold text-slate-300">Ukuran Teks &amp; Panel</span>
              <span className="font-mono text-sky-400 font-bold">{Math.round(settings.scale * 100)}%</span>
            </div>
            <input
              type="range"
              min={70}
              max={150}
              step={5}
              value={Math.round(settings.scale * 100)}
              onChange={(e) => updateRoot("scale", Number(e.target.value) / 100)}
              className="w-full accent-sky-500 cursor-pointer"
            />
          </div>
        </div>

        {/* Hotkeys */}
        <div className="grid grid-cols-1 md:grid-cols-2 gap-4 pt-2 border-t border-slate-800">
          <div className="p-3.5 rounded-xl bg-slate-950/70 border border-slate-800 flex items-center justify-between gap-3">
            <div>
              <div className="text-xs font-bold text-slate-200 flex items-center gap-1.5">
                <Keyboard className="w-3.5 h-3.5 text-sky-400" />
                <span>Tampilkan / Sembunyikan HUD</span>
              </div>
              <div className="text-[11px] text-slate-400 mt-0.5 font-mono">
                {capturingKey === "toggle"
                  ? "Tekan kombinasi tombol baru..."
                  : formatHotkeyLabel(settings.toggleHotkeyVk, settings.toggleHotkeyMod)}
              </div>
            </div>
            <button
              type="button"
              onClick={() => setCapturingKey(capturingKey === "toggle" ? null : "toggle")}
              className={`px-3 py-1.5 rounded-lg text-xs font-bold cursor-pointer transition-all ${
                capturingKey === "toggle"
                  ? "bg-amber-500 text-slate-950"
                  : "bg-slate-800 hover:bg-slate-700 text-slate-200 border border-slate-700"
              }`}
            >
              {capturingKey === "toggle" ? "Batal" : "Ubah"}
            </button>
          </div>

          <div className="p-3.5 rounded-xl bg-slate-950/70 border border-slate-800 flex items-center justify-between gap-3">
            <div>
              <div className="text-xs font-bold text-slate-200 flex items-center gap-1.5">
                <Move className="w-3.5 h-3.5 text-emerald-400" />
                <span>Atur Posisi HUD di Kabin</span>
              </div>
              <div className="text-[11px] text-slate-400 mt-0.5 font-mono">
                {capturingKey === "edit"
                  ? "Tekan kombinasi tombol baru..."
                  : formatHotkeyLabel(settings.editHotkeyVk, settings.editHotkeyMod)}
              </div>
            </div>
            <button
              type="button"
              onClick={() => setCapturingKey(capturingKey === "edit" ? null : "edit")}
              className={`px-3 py-1.5 rounded-lg text-xs font-bold cursor-pointer transition-all ${
                capturingKey === "edit"
                  ? "bg-amber-500 text-slate-950"
                  : "bg-slate-800 hover:bg-slate-700 text-slate-200 border border-slate-700"
              }`}
            >
              {capturingKey === "edit" ? "Batal" : "Ubah"}
            </button>
          </div>
        </div>
      </div>

      {/* COMPONENT TOGGLES */}
      <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-6">
        <div className="flex items-center gap-2.5">
          <Gauge className="w-5 h-5 text-sky-400" />
          <h3 className="text-sm font-bold text-slate-100 uppercase tracking-wider">
            Pilih Informasi yang Ditampilkan
          </h3>
        </div>

        {/* Group 1: Truck & Fuel */}
        <div className="space-y-2.5">
          <h4 className="text-xs font-bold text-sky-400 uppercase tracking-wider">Truk, Mesin &amp; Bahan Bakar</h4>
          <div className="grid grid-cols-1 md:grid-cols-2 gap-2.5">
            <ToggleRow label="Nomor Lambung / Pelat Truk" checked={c.truckFleetOrPlate} onChange={(v) => updateComponent("truckFleetOrPlate", v)} />
            <ToggleRow label="Merek & Model Truk" checked={c.truckBrandModel} onChange={(v) => updateComponent("truckBrandModel", v)} />
            <ToggleRow label="Kecepatan" checked={c.truckSpeed} onChange={(v) => updateComponent("truckSpeed", v)} />
            <ToggleRow label="Indikator Cruise Control" checked={c.truckCruiseControl} onChange={(v) => updateComponent("truckCruiseControl", v)} />
            <ToggleRow label="Posisi Gigi" checked={c.truckGear} onChange={(v) => updateComponent("truckGear", v)} />
            <ToggleRow label="Kerusakan Truk" checked={c.truckDamage} onChange={(v) => updateComponent("truckDamage", v)} />
            <ToggleRow label="Angka RPM Mesin" checked={c.truckRpm} onChange={(v) => updateComponent("truckRpm", v)} />
            <ToggleRow label="Bar Animasi RPM" checked={c.truckRpmBar} onChange={(v) => updateComponent("truckRpmBar", v)} />
            <ToggleRow label="Odometer Truk" checked={c.truckOdometer} onChange={(v) => updateComponent("truckOdometer", v)} />
            <ToggleRow label="Level Retarder" checked={c.truckRetarder} onChange={(v) => updateComponent("truckRetarder", v)} />
            <ToggleRow label="Tekanan Angin Rem" checked={c.truckAirPressure} onChange={(v) => updateComponent("truckAirPressure", v)} />
            <ToggleRow label="Indikator As Roda Terangkat (Truk)" checked={c.truckLiftAxle} onChange={(v) => updateComponent("truckLiftAxle", v)} />
            <ToggleRow label="Seksi Bahan Bakar" checked={c.fuelSection} onChange={(v) => updateComponent("fuelSection", v)} />
            <ToggleRow label="Volume BBM (Liter)" checked={c.fuelVolume} onChange={(v) => updateComponent("fuelVolume", v)} />
            <ToggleRow label="Sisa Jarak Tempuh BBM" checked={c.fuelRange} onChange={(v) => updateComponent("fuelRange", v)} />
            <ToggleRow
              label="Indikator Lampu & Sein"
              hint="Ikon lampu, sein, rotator & rem parkir dengan lebar tetap agar HUD tidak goyang"
              checked={c.indicatorsSection}
              onChange={(v) => updateComponent("indicatorsSection", v)}
            />
          </div>
        </div>

        {/* Group 2: Trailer */}
        <div className="space-y-2.5 pt-3 border-t border-slate-800/80">
          <h4 className="text-xs font-bold text-sky-400 uppercase tracking-wider">Trailer</h4>
          <div className="grid grid-cols-1 md:grid-cols-2 gap-2.5">
            <ToggleRow label="Kerusakan Trailer" checked={c.trailerDamage} onChange={(v) => updateComponent("trailerDamage", v)} />
            <ToggleRow label="Indikator As Roda Trailer" checked={c.trailerLiftAxle} onChange={(v) => updateComponent("trailerLiftAxle", v)} />
          </div>
        </div>

        {/* Group 3: Job & Nismara */}
        <div className="space-y-2.5 pt-3 border-t border-slate-800/80">
          <h4 className="text-xs font-bold text-sky-400 uppercase tracking-wider">Pekerjaan &amp; Penilaian Nismara</h4>
          <div className="grid grid-cols-1 md:grid-cols-2 gap-2.5">
            <ToggleRow label="Tampilkan Info Pekerjaan" checked={c.jobInfo} onChange={(v) => updateComponent("jobInfo", v)} />
            <ToggleRow label="Nomor ID Pekerjaan" checked={c.jobTrackedId} onChange={(v) => updateComponent("jobTrackedId", v)} />
            <ToggleRow
              label="Status Real Miles & Cooldown"
              hint="Menampilkan hitung mundur 20 detik sebelum kena Race Miles"
              checked={c.jobMilesType}
              onChange={(v) => updateComponent("jobMilesType", v)}
            />
            <ToggleRow label="Efek Kedip saat Cooldown" checked={c.jobMilesBlink} onChange={(v) => updateComponent("jobMilesBlink", v)} />
            <ToggleRow
              label="Penilaian Gaya Mengemudi"
              hint="Skor kenyamanan & grade (S, A, B, C, D) selama perjalanan"
              checked={c.jobDrivingStyle}
              onChange={(v) => updateComponent("jobDrivingStyle", v)}
            />
            <ToggleRow label="Badge Status Hardcore" checked={c.jobHardcoreBadge} onChange={(v) => updateComponent("jobHardcoreBadge", v)} />
            <ToggleRow label="Kota Asal & Tujuan" checked={c.jobRoute} onChange={(v) => updateComponent("jobRoute", v)} />
            <ToggleRow label="Nama Kargo" checked={c.jobCargo} onChange={(v) => updateComponent("jobCargo", v)} />
            <ToggleRow label="Berat Kargo (Ton)" checked={c.jobCargoMass} onChange={(v) => updateComponent("jobCargoMass", v)} />
            <ToggleRow
              label="Harga Kargo (NC Terkunci)"
              hint="Tarif NC/km yang terkunci saat job dimulai beserta estimasi NC"
              checked={c.jobCargoPrice}
              onChange={(v) => updateComponent("jobCargoPrice", v)}
            />
            <ToggleRow label="Kerusakan Kargo" checked={c.jobCargoDamage} onChange={(v) => updateComponent("jobCargoDamage", v)} />
            <ToggleRow label="Jarak Tercatat" checked={c.jobLoggedDistance} onChange={(v) => updateComponent("jobLoggedDistance", v)} />
            <ToggleRow label="Konsumsi BBM Perjalanan (L/100km)" checked={c.jobFuelEconomy} onChange={(v) => updateComponent("jobFuelEconomy", v)} />
          </div>
        </div>

        {/* Group 4: Navigation & Rest */}
        <div className="space-y-3 pt-3 border-t border-slate-800/80">
          <h4 className="text-xs font-bold text-sky-400 uppercase tracking-wider">Navigasi &amp; Waktu Istirahat</h4>
          <div className="grid grid-cols-1 md:grid-cols-3 gap-2.5">
            <ToggleRow label="Seksi Navigasi" checked={c.navSection} onChange={(v) => updateComponent("navSection", v)} />
            <ToggleRow label="Sisa Jarak Tujuan" checked={c.navRemainingDistance} onChange={(v) => updateComponent("navRemainingDistance", v)} />
            <ToggleRow label="Batas Kecepatan Jalan" checked={c.navSpeedLimit} onChange={(v) => updateComponent("navSpeedLimit", v)} />
          </div>

          <div className="grid grid-cols-1 md:grid-cols-2 gap-3 pt-1">
            {/* ETA Time Format */}
            <div className="p-3.5 rounded-xl bg-slate-950/60 border border-slate-800/80 space-y-2">
              <div className="text-xs font-semibold text-slate-200">Format Waktu Tiba (ETA)</div>
              <div className="grid grid-cols-2 sm:grid-cols-4 gap-1.5">
                {[
                  { id: "off", label: "Mati", real: false, game: false },
                  { id: "real", label: "Real (~7m)", real: true, game: false },
                  { id: "game", label: "Game (2h 8m)", real: false, game: true },
                  { id: "both", label: "Keduanya", real: true, game: true },
                ].map((opt) => {
                  const active = c.navRealEta === opt.real && c.navRemainingTime === opt.game;
                  return (
                    <button
                      key={opt.id}
                      type="button"
                      onClick={() =>
                        persistSettings({
                          ...settings,
                          components: {
                            ...settings.components,
                            navRealEta: opt.real,
                            navRemainingTime: opt.game,
                          },
                        })
                      }
                      className={`px-2 py-1.5 rounded-lg border text-[11px] font-semibold transition-all cursor-pointer ${
                        active
                          ? "bg-sky-500/20 text-sky-300 border-sky-500/50"
                          : "bg-slate-900/70 text-slate-400 border-slate-800 hover:bg-slate-800"
                      }`}
                    >
                      {opt.label}
                    </button>
                  );
                })}
              </div>
            </div>

            {/* Rest Time Format */}
            <div className="p-3.5 rounded-xl bg-slate-950/60 border border-slate-800/80 space-y-2">
              <div className="text-xs font-semibold text-slate-200">Format Sisa Istirahat (Rest)</div>
              <div className="grid grid-cols-2 sm:grid-cols-4 gap-1.5">
                {[
                  { id: "off", label: "Mati", real: false, game: false },
                  { id: "real", label: "Real (~31m)", real: true, game: false },
                  { id: "game", label: "Game (10h)", real: false, game: true },
                  { id: "both", label: "Keduanya", real: true, game: true },
                ].map((opt) => {
                  const active = c.restRealTime === opt.real && c.restGameTime === opt.game;
                  return (
                    <button
                      key={opt.id}
                      type="button"
                      onClick={() =>
                        persistSettings({
                          ...settings,
                          components: {
                            ...settings.components,
                            restRealTime: opt.real,
                            restGameTime: opt.game,
                          },
                        })
                      }
                      className={`px-2 py-1.5 rounded-lg border text-[11px] font-semibold transition-all cursor-pointer ${
                        active
                          ? "bg-sky-500/20 text-sky-300 border-sky-500/50"
                          : "bg-slate-900/70 text-slate-400 border-slate-800 hover:bg-slate-800"
                      }`}
                    >
                      {opt.label}
                    </button>
                  );
                })}
              </div>
            </div>
          </div>
        </div>

        {/* Group 5: Other & Sound Alerts */}
        <div className="space-y-2.5 pt-3 border-t border-slate-800/80">
          <h4 className="text-xs font-bold text-sky-400 uppercase tracking-wider">Info Tambahan &amp; Peringatan Suara</h4>
          <div className="grid grid-cols-1 md:grid-cols-2 gap-2.5">
            <ToggleRow label="Server Multiplayer Aktif" checked={c.mpServer} onChange={(v) => updateComponent("mpServer", v)} />
            <ToggleRow label="Indikator Sedang Merekam" checked={c.recordingStatus} onChange={(v) => updateComponent("recordingStatus", v)} />
            <ToggleRow label="Status Saluran Radio" checked={c.radioStatus} onChange={(v) => updateComponent("radioStatus", v)} />
            <ToggleRow label="Jam Dunia Nyata" checked={c.realClock} onChange={(v) => updateComponent("realClock", v)} />
            <ToggleRow label="Jam di Dalam Game" checked={c.gameClock} onChange={(v) => updateComponent("gameClock", v)} />
            <ToggleRow label="Judul Seksi (Mode Vertikal)" checked={settings.showSectionTitles} onChange={(v) => updateRoot("showSectionTitles", v)} />
          </div>

          <div className="mt-3 p-4 rounded-xl bg-slate-950/70 border border-slate-800 flex flex-wrap items-center justify-between gap-4">
            <div className="flex items-center gap-2.5">
              <Volume2 className="w-4 h-4 text-amber-400 shrink-0" />
              <div>
                <div className="text-xs font-bold text-slate-200">Peringatan Suara Batas Kecepatan</div>
                <div className="text-[11px] text-slate-400">
                  Bunyi beep singkat saat kecepatan melebihi rambu jalan ditambah toleransi.
                </div>
              </div>
            </div>

            <div className="flex items-center gap-3">
              <div className="flex items-center gap-1.5 text-xs text-slate-300">
                <span>Toleransi</span>
                <input
                  type="number"
                  min={0}
                  max={40}
                  value={settings.speedLimitToleranceKmh}
                  onChange={(e) =>
                    updateRoot("speedLimitToleranceKmh", Math.max(0, Math.min(40, Number(e.target.value) || 0)))
                  }
                  className="w-16 px-2 py-1 rounded-lg bg-slate-900 border border-slate-700 text-center font-mono text-white"
                />
                <span>km/h</span>
              </div>

              <button
                type="button"
                role="switch"
                aria-checked={settings.speedLimitAlertEnabled}
                onClick={() => updateRoot("speedLimitAlertEnabled", !settings.speedLimitAlertEnabled)}
                className={`relative inline-flex h-6 w-11 shrink-0 items-center rounded-full transition-colors cursor-pointer ${
                  settings.speedLimitAlertEnabled ? "bg-amber-500" : "bg-slate-700"
                }`}
              >
                <span
                  className={`inline-block h-4 w-4 transform rounded-full bg-white transition-transform ${
                    settings.speedLimitAlertEnabled ? "translate-x-6" : "translate-x-1"
                  }`}
                />
              </button>
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}
