import { useCallback, useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import {
  Camera,
  Check,
  Download,
  Gamepad2,
  Image as ImageIcon,
  Keyboard,
  RotateCcw,
  Trash2,
  Upload,
} from "lucide-react";

interface CustomWallpaperEntry {
  filename: string;
  data_url: string;
}

interface PhoneCustomizationState {
  lockscreen_wallpaper: string;
  homescreen_wallpaper: string;
  phone_frame_color: number;
  toggle_hotkey_vk: number;
  toggle_hotkey_mod: number;
  toggle_controller_bind: string;
  toggle_controller_label: string;
  custom_wallpapers: CustomWallpaperEntry[];
}

interface GameScreenshotItem {
  path: string;
  filename: string;
  game: string;
  preview_data_url: string;
}

interface CapturedControllerBind {
  bind: string;
  label: string;
}

interface Props {
  onNotify: (msg: string, isError?: boolean) => void;
}

const PRESET_THEMES = [
  {
    id: "ultramarine",
    name: "Ultramarine",
    grad: "linear-gradient(135deg, #2563eb 0%, #1e1b4b 55%, #020617 100%)",
  },
  {
    id: "midnight",
    name: "Midnight",
    grad: "linear-gradient(135deg, #334155 0%, #0f172a 55%, #000000 100%)",
  },
  {
    id: "executive",
    name: "Executive Gold",
    grad: "linear-gradient(135deg, #d97706 0%, #292524 55%, #000000 100%)",
  },
  {
    id: "cyberpunk",
    name: "Cyberpunk",
    grad: "linear-gradient(135deg, #c026d3 0%, #3b0764 55%, #020617 100%)",
  },
  {
    id: "sunset",
    name: "Sunset",
    grad: "linear-gradient(135deg, #e11d48 0%, #7c2d12 55%, #020617 100%)",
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
    5: "Mouse 4",
    6: "Mouse 5",
    4: "Mouse Tengah",
    9: "Tab",
    19: "Pause",
    32: "Spasi",
    33: "Page Up",
    34: "Page Down",
    35: "End",
    36: "Home",
    45: "Insert",
    46: "Delete",
    106: "Numpad *",
    107: "Numpad +",
    109: "Numpad -",
    110: "Numpad .",
    111: "Numpad /",
    145: "Scroll Lock",
    186: ";",
    187: "=",
    188: ",",
    189: "-",
    190: ".",
    191: "/",
    192: "`",
    219: "[",
    220: "\\",
    221: "]",
    222: "'",
  };
  return `${prefix}${special[vk] || `Tombol ${vk}`}`;
}

function browserKeyToVk(e: KeyboardEvent): number | null {
  const code = e.code;
  if (/^F([1-9]|1[0-9]|2[0-4])$/.test(code)) {
    return 111 + parseInt(code.slice(1), 10);
  }
  if (/^Key[A-Z]$/.test(code)) {
    return code.charCodeAt(3);
  }
  if (/^Digit[0-9]$/.test(code)) {
    return code.charCodeAt(5);
  }
  if (/^Numpad[0-9]$/.test(code)) {
    return 96 + parseInt(code.slice(6), 10);
  }
  const map: Record<string, number> = {
    Insert: 45,
    Delete: 46,
    Home: 36,
    End: 35,
    PageUp: 33,
    PageDown: 34,
    Tab: 9,
    Space: 32,
    Pause: 19,
    ScrollLock: 145,
    Backquote: 192,
    Minus: 189,
    Equal: 187,
    BracketLeft: 219,
    BracketRight: 221,
    Backslash: 220,
    Semicolon: 186,
    Quote: 222,
    Comma: 188,
    Period: 190,
    Slash: 191,
    NumpadMultiply: 106,
    NumpadAdd: 107,
    NumpadSubtract: 109,
    NumpadDecimal: 110,
    NumpadDivide: 111,
  };
  if (map[code]) return map[code];
  if (e.keyCode > 0 && e.keyCode < 256) return e.keyCode;
  return null;
}

export function PhoneCustomizationSection({ onNotify }: Props) {
  const [state, setState] = useState<PhoneCustomizationState | null>(null);
  const [target, setTarget] = useState<"both" | "lock" | "home">("both");
  const [urlInput, setUrlInput] = useState("");
  const [busyUrl, setBusyUrl] = useState(false);
  const [busyFile, setBusyFile] = useState(false);

  const [showScreenshots, setShowScreenshots] = useState(false);
  const [screenshots, setScreenshots] = useState<GameScreenshotItem[]>([]);
  const [loadingScreenshots, setLoadingScreenshots] = useState(false);

  const [capturingKey, setCapturingKey] = useState(false);
  const [capturingController, setCapturingController] = useState(false);

  const loadState = useCallback(async () => {
    try {
      const res = await invoke<PhoneCustomizationState>("get_phone_customization");
      setState(res);
    } catch (err) {
      console.warn("[PhoneCustomization] load error:", err);
    }
  }, []);

  useEffect(() => {
    loadState();
  }, [loadState]);

  // Capture keyboard or mouse side button inside Companion Settings
  useEffect(() => {
    if (!capturingKey || !state) return;

    const handleKeyDown = async (e: KeyboardEvent) => {
      e.preventDefault();
      e.stopPropagation();
      if (e.key === "Escape") {
        setCapturingKey(false);
        return;
      }
      if (
        e.key === "Control" ||
        e.key === "Alt" ||
        e.key === "Shift" ||
        e.key === "Meta"
      ) {
        return;
      }
      const vk = browserKeyToVk(e);
      if (!vk) return;
      const mod = (e.ctrlKey ? 1 : 0) | (e.altKey ? 2 : 0) | (e.shiftKey ? 4 : 0);
      setCapturingKey(false);
      try {
        const updated = await invoke<PhoneCustomizationState>("save_keybind_settings", {
          hotkeyVk: vk,
          hotkeyMod: mod,
          controllerBind: state.toggle_controller_bind,
          controllerLabel: state.toggle_controller_label,
        });
        setState(updated);
        onNotify(`Tombol buka HP diubah menjadi ${formatHotkeyLabel(vk, mod)}.`);
      } catch (err) {
        onNotify(String(err || "Gagal menyimpan tombol pintasan."), true);
      }
    };

    const handleMouseDown = async (e: MouseEvent) => {
      if (e.button !== 3 && e.button !== 4) return;
      e.preventDefault();
      e.stopPropagation();
      const vk = e.button === 4 ? 6 : 5; // VK_XBUTTON2 / VK_XBUTTON1
      const mod = (e.ctrlKey ? 1 : 0) | (e.altKey ? 2 : 0) | (e.shiftKey ? 4 : 0);
      setCapturingKey(false);
      try {
        const updated = await invoke<PhoneCustomizationState>("save_keybind_settings", {
          hotkeyVk: vk,
          hotkeyMod: mod,
          controllerBind: state.toggle_controller_bind,
          controllerLabel: state.toggle_controller_label,
        });
        setState(updated);
        onNotify(`Tombol buka HP diubah menjadi ${formatHotkeyLabel(vk, mod)}.`);
      } catch (err) {
        onNotify(String(err || "Gagal menyimpan tombol pintasan."), true);
      }
    };

    window.addEventListener("keydown", handleKeyDown, true);
    window.addEventListener("mousedown", handleMouseDown, true);
    return () => {
      window.removeEventListener("keydown", handleKeyDown, true);
      window.removeEventListener("mousedown", handleMouseDown, true);
    };
  }, [capturingKey, state, onNotify]);

  const handleResetKeyboard = async () => {
    if (!state) return;
    try {
      const updated = await invoke<PhoneCustomizationState>("save_keybind_settings", {
        hotkeyVk: 122,
        hotkeyMod: 0,
        controllerBind: state.toggle_controller_bind,
        controllerLabel: state.toggle_controller_label,
      });
      setState(updated);
      onNotify("Tombol keyboard dikembalikan ke F11.");
    } catch (err) {
      onNotify(String(err || "Gagal mereset tombol."), true);
    }
  };

  const handleCaptureController = async () => {
    if (!state || capturingController) return;
    setCapturingKey(false);
    setCapturingController(true);
    try {
      const captured = await invoke<CapturedControllerBind>("capture_controller_button", {
        timeoutMs: 6000,
      });
      const updated = await invoke<PhoneCustomizationState>("save_keybind_settings", {
        hotkeyVk: state.toggle_hotkey_vk,
        hotkeyMod: state.toggle_hotkey_mod,
        controllerBind: captured.bind,
        controllerLabel: captured.label,
      });
      setState(updated);
      onNotify(`Tombol berhasil disimpan: ${captured.label}`);
    } catch (err) {
      onNotify(String(err || "Tidak ada tombol controller yang terdeteksi."), true);
    } finally {
      setCapturingController(false);
    }
  };

  const handleClearController = async () => {
    if (!state) return;
    try {
      const updated = await invoke<PhoneCustomizationState>("save_keybind_settings", {
        hotkeyVk: state.toggle_hotkey_vk,
        hotkeyMod: state.toggle_hotkey_mod,
        controllerBind: "",
        controllerLabel: "",
      });
      setState(updated);
      onNotify("Pintasan gamepad/setir dihapus.");
    } catch (err) {
      onNotify(String(err || "Gagal menghapus pintasan controller."), true);
    }
  };

  const handleImportFile = async () => {
    setBusyFile(true);
    try {
      const updated = await invoke<PhoneCustomizationState | null>("import_wallpaper_dialog", {
        target,
      });
      if (updated) {
        setState(updated);
        onNotify("Wallpaper berhasil ditambahkan dan dipasang.");
      }
    } catch (err) {
      onNotify(String(err || "Gagal menambahkan foto wallpaper."), true);
    } finally {
      setBusyFile(false);
    }
  };

  const handleDownloadUrl = async () => {
    const clean = urlInput.trim();
    if (!clean) {
      onNotify("Masukkan tautan gambar terlebih dulu.", true);
      return;
    }
    setBusyUrl(true);
    try {
      const updated = await invoke<PhoneCustomizationState>("download_wallpaper_url", {
        url: clean,
        target,
      });
      setState(updated);
      setUrlInput("");
      onNotify("Wallpaper berhasil diunduh dan dipasang.");
    } catch (err) {
      onNotify(String(err || "Gagal mengunduh gambar."), true);
    } finally {
      setBusyUrl(false);
    }
  };

  const handleSelectWallpaper = async (spec: string) => {
    try {
      const updated = await invoke<PhoneCustomizationState>("set_phone_wallpaper", {
        target,
        spec,
      });
      setState(updated);
      onNotify("Wallpaper Companion Phone diperbarui.");
    } catch (err) {
      onNotify(String(err || "Gagal mengubah wallpaper."), true);
    }
  };

  const handleDeleteWallpaper = async (filename: string) => {
    try {
      const updated = await invoke<PhoneCustomizationState>("delete_custom_wallpaper", {
        filename,
      });
      setState(updated);
      onNotify("Foto wallpaper dihapus.");
    } catch (err) {
      onNotify(String(err || "Gagal menghapus wallpaper."), true);
    }
  };

  const handleToggleScreenshots = async () => {
    if (showScreenshots) {
      setShowScreenshots(false);
      return;
    }
    setShowScreenshots(true);
    setLoadingScreenshots(true);
    try {
      const items = await invoke<GameScreenshotItem[]>("list_game_screenshots");
      setScreenshots(items);
    } catch (err) {
      onNotify(String(err || "Gagal memuat screenshot game."), true);
    } finally {
      setLoadingScreenshots(false);
    }
  };

  const handleImportScreenshot = async (path: string) => {
    try {
      const updated = await invoke<PhoneCustomizationState>("import_game_screenshot", {
        path,
        target,
      });
      setState(updated);
      setShowScreenshots(false);
      onNotify("Screenshot game dipasang sebagai wallpaper Companion Phone.");
    } catch (err) {
      onNotify(String(err || "Gagal memasang screenshot."), true);
    }
  };

  const isSpecActive = (spec: string) => {
    if (!state) return false;
    if (target === "both") {
      return state.lockscreen_wallpaper === spec && state.homescreen_wallpaper === spec;
    }
    return target === "home"
      ? state.homescreen_wallpaper === spec
      : state.lockscreen_wallpaper === spec;
  };

  const currentHotkeyLabel = state
    ? formatHotkeyLabel(state.toggle_hotkey_vk, state.toggle_hotkey_mod)
    : "F11";

  return (
    <div className="space-y-6">
      {/* KEYBIND CARD */}
      <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-4">
        <div className="space-y-1">
          <h4 className="text-sm font-bold text-white flex items-center gap-2">
            <Keyboard className="w-4 h-4 text-sky-400" />
            <span>Pintasan Buka Companion Phone</span>
          </h4>
          <p className="text-xs text-slate-400">
            Atur tombol keyboard, mouse, gamepad, atau steering wheel untuk membuka Companion Phone di dalam game. Perubahan langsung aktif tanpa restart game.
          </p>
        </div>

        <div className="grid grid-cols-1 md:grid-cols-2 gap-3">
          {/* Slot 1: Keyboard / Mouse */}
          <div
            className={`p-4 rounded-xl border transition-colors ${
              capturingKey
                ? "bg-sky-500/10 border-sky-400/60"
                : "bg-slate-950/60 border-slate-800"
            }`}
          >
            <div className="flex items-center justify-between gap-2 mb-2">
              <span className="text-[11px] font-bold uppercase tracking-wider text-slate-400">
                Keyboard / Mouse
              </span>
              {state && (state.toggle_hotkey_vk !== 122 || state.toggle_hotkey_mod !== 0) && (
                <button
                  type="button"
                  onClick={handleResetKeyboard}
                  className="inline-flex items-center gap-1 text-[11px] text-slate-400 hover:text-white cursor-pointer"
                >
                  <RotateCcw className="w-3 h-3" />
                  <span>Reset F11</span>
                </button>
              )}
            </div>
            <div className="flex items-center justify-between gap-3">
              <span
                className={`text-sm font-bold ${
                  capturingKey ? "text-sky-300" : "text-white"
                }`}
              >
                {capturingKey ? "Tekan tombol baru... (Esc batal)" : currentHotkeyLabel}
              </span>
              <button
                type="button"
                onClick={() => {
                  setCapturingController(false);
                  setCapturingKey((v) => !v);
                }}
                className={`px-3 py-1.5 rounded-lg text-xs font-bold transition-colors cursor-pointer ${
                  capturingKey
                    ? "bg-rose-500/20 text-rose-300 border border-rose-500/40"
                    : "bg-sky-500/15 hover:bg-sky-500/25 text-sky-300 border border-sky-500/30"
                }`}
              >
                {capturingKey ? "Batal" : "Ubah Tombol"}
              </button>
            </div>
          </div>

          {/* Slot 2: Gamepad / Steering Wheel */}
          <div
            className={`p-4 rounded-xl border transition-colors ${
              capturingController
                ? "bg-emerald-500/10 border-emerald-400/60"
                : "bg-slate-950/60 border-slate-800"
            }`}
          >
            <div className="flex items-center justify-between gap-2 mb-2">
              <span className="text-[11px] font-bold uppercase tracking-wider text-slate-400 flex items-center gap-1.5">
                <Gamepad2 className="w-3.5 h-3.5 text-emerald-400" />
                <span>Gamepad / Steering Wheel</span>
              </span>
              {state?.toggle_controller_bind && !capturingController && (
                <button
                  type="button"
                  onClick={handleClearController}
                  className="text-[11px] text-rose-400 hover:text-rose-300 cursor-pointer"
                >
                  Hapus
                </button>
              )}
            </div>
            <div className="flex items-center justify-between gap-3">
              <span
                className={`text-sm font-bold truncate ${
                  capturingController
                    ? "text-emerald-300"
                    : state?.toggle_controller_label
                    ? "text-white"
                    : "text-slate-500"
                }`}
              >
                {capturingController
                  ? "Tekan tombol di setir/gamepad..."
                  : state?.toggle_controller_label || "Belum diatur"}
              </span>
              <button
                type="button"
                disabled={capturingController}
                onClick={handleCaptureController}
                className="px-3 py-1.5 rounded-lg text-xs font-bold bg-emerald-500/15 hover:bg-emerald-500/25 text-emerald-300 border border-emerald-500/30 transition-colors cursor-pointer disabled:opacity-60 shrink-0"
              >
                {capturingController ? "Menunggu..." : "Rekam Tombol"}
              </button>
            </div>
          </div>
        </div>
      </div>

      {/* WALLPAPER CUSTOMIZATION CARD */}
      <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-4">
        <div className="flex flex-wrap items-start justify-between gap-3">
          <div className="space-y-1">
            <h4 className="text-sm font-bold text-white flex items-center gap-2">
              <ImageIcon className="w-4 h-4 text-sky-400" />
              <span>Wallpaper Companion Phone</span>
            </h4>
            <p className="text-xs text-slate-400">
              Pilih foto dari PC, ambil langsung dari screenshot ETS2/ATS, atau unduh dari tautan gambar.
            </p>
          </div>

          {/* Target Switcher */}
          <div className="inline-flex rounded-xl bg-slate-950/80 border border-slate-800 p-1">
            {(
              [
                { id: "both", label: "Keduanya" },
                { id: "lock", label: "Layar Kunci" },
                { id: "home", label: "Beranda" },
              ] as const
            ).map((t) => (
              <button
                key={t.id}
                type="button"
                onClick={() => setTarget(t.id)}
                className={`px-3 py-1 rounded-lg text-xs font-bold transition-colors cursor-pointer ${
                  target === t.id
                    ? "bg-sky-500 text-slate-950"
                    : "text-slate-400 hover:text-white"
                }`}
              >
                {t.label}
              </button>
            ))}
          </div>
        </div>

        {/* Upload / Screenshot / URL Actions */}
        <div className="flex flex-col sm:flex-row gap-2.5">
          <button
            type="button"
            disabled={busyFile}
            onClick={handleImportFile}
            className="px-3.5 py-2 rounded-xl bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold text-xs flex items-center justify-center gap-1.5 transition-colors cursor-pointer disabled:opacity-50 shrink-0"
          >
            <Upload className="w-3.5 h-3.5" />
            <span>{busyFile ? "Menyimpan..." : "Pilih Foto dari PC"}</span>
          </button>

          <button
            type="button"
            onClick={handleToggleScreenshots}
            className={`px-3.5 py-2 rounded-xl border text-xs font-bold flex items-center justify-center gap-1.5 transition-colors cursor-pointer shrink-0 ${
              showScreenshots
                ? "bg-violet-500/20 border-violet-400/50 text-violet-200"
                : "bg-slate-800 hover:bg-slate-700 border-slate-700 text-slate-200"
            }`}
          >
            <Camera className="w-3.5 h-3.5 text-violet-400" />
            <span>Ambil dari Screenshot Game</span>
          </button>

          <div className="flex-1 flex gap-2">
            <input
              type="text"
              value={urlInput}
              onChange={(e) => setUrlInput(e.target.value)}
              placeholder="Tempel tautan gambar https://..."
              className="flex-1 min-w-0 rounded-xl bg-slate-950/70 border border-slate-700/80 px-3 py-2 text-xs text-white placeholder:text-slate-500 focus:outline-none focus:border-sky-400"
            />
            <button
              type="button"
              disabled={busyUrl}
              onClick={handleDownloadUrl}
              className="px-3.5 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-200 text-xs font-bold flex items-center gap-1.5 transition-colors cursor-pointer disabled:opacity-50 shrink-0"
            >
              <Download className="w-3.5 h-3.5 text-sky-400" />
              <span>{busyUrl ? "Mengunduh..." : "Unduh"}</span>
            </button>
          </div>
        </div>

        {/* Game Screenshot Picker Drawer */}
        {showScreenshots && (
          <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 space-y-3">
            <div className="flex items-center justify-between">
              <span className="text-xs font-bold text-slate-200">
                Screenshot Terbaru ETS2 &amp; ATS
              </span>
              <button
                type="button"
                onClick={() => setShowScreenshots(false)}
                className="text-xs text-slate-400 hover:text-white cursor-pointer"
              >
                Tutup
              </button>
            </div>
            {loadingScreenshots ? (
              <p className="text-xs text-slate-400">Memuat daftar screenshot...</p>
            ) : screenshots.length === 0 ? (
              <p className="text-xs text-slate-400">
                Belum ada screenshot ditemukan di folder dokumen ETS2 atau ATS.
              </p>
            ) : (
              <div className="grid grid-cols-2 sm:grid-cols-4 gap-2.5">
                {screenshots.map((sc) => (
                  <button
                    key={sc.path}
                    type="button"
                    onClick={() => handleImportScreenshot(sc.path)}
                    className="group relative h-24 rounded-xl overflow-hidden border border-slate-700 hover:border-sky-400 transition-all cursor-pointer bg-slate-900 text-left"
                  >
                    {sc.preview_data_url && (
                      <img
                        src={sc.preview_data_url}
                        alt={sc.filename}
                        className="w-full h-full object-cover group-hover:scale-105 transition-transform"
                      />
                    )}
                    <div className="absolute inset-x-0 bottom-0 bg-gradient-to-t from-black/85 to-transparent px-2 py-1 flex items-center justify-between">
                      <span className="text-[10px] font-bold text-white">{sc.game}</span>
                      <span className="text-[10px] text-sky-300 font-semibold">Pasang</span>
                    </div>
                  </button>
                ))}
              </div>
            )}
          </div>
        )}

        {/* Custom Saved Wallpapers */}
        {state && state.custom_wallpapers.length > 0 && (
          <div className="space-y-2">
            <p className="text-[11px] font-bold uppercase tracking-wider text-slate-400">
              Koleksi Foto Saya ({state.custom_wallpapers.length})
            </p>
            <div className="grid grid-cols-3 sm:grid-cols-6 gap-2.5">
              {state.custom_wallpapers.map((wp) => {
                const active = isSpecActive(wp.filename);
                return (
                  <div
                    key={wp.filename}
                    onClick={() => handleSelectWallpaper(wp.filename)}
                    className={`relative h-28 rounded-xl overflow-hidden cursor-pointer border-2 transition-all bg-slate-950 ${
                      active
                        ? "border-sky-400 shadow-lg shadow-sky-500/20"
                        : "border-slate-800 hover:border-slate-600"
                    }`}
                  >
                    <img
                      src={wp.data_url}
                      alt={wp.filename}
                      className="w-full h-full object-cover"
                    />
                    {active && (
                      <div className="absolute top-1.5 left-1.5 w-5 h-5 rounded-full bg-sky-400 text-slate-950 flex items-center justify-center">
                        <Check className="w-3 h-3 stroke-[3]" />
                      </div>
                    )}
                    <button
                      type="button"
                      onClick={(e) => {
                        e.stopPropagation();
                        handleDeleteWallpaper(wp.filename);
                      }}
                      title="Hapus foto"
                      className="absolute top-1.5 right-1.5 w-6 h-6 rounded-lg bg-slate-950/80 hover:bg-rose-500/80 text-rose-300 hover:text-white flex items-center justify-center transition-colors cursor-pointer"
                    >
                      <Trash2 className="w-3 h-3" />
                    </button>
                  </div>
                );
              })}
            </div>
          </div>
        )}

        {/* Built-in Theme Presets */}
        <div className="space-y-2">
          <p className="text-[11px] font-bold uppercase tracking-wider text-slate-400">
            Tema Bawaan
          </p>
          <div className="grid grid-cols-2 sm:grid-cols-5 gap-2.5">
            {PRESET_THEMES.map((t) => {
              const spec = `preset:${t.id}`;
              const active = isSpecActive(spec);
              return (
                <button
                  key={t.id}
                  type="button"
                  onClick={() => handleSelectWallpaper(spec)}
                  className={`flex items-center gap-2.5 p-2.5 rounded-xl border text-left transition-all cursor-pointer ${
                    active
                      ? "bg-sky-500/15 border-sky-400/60 text-white"
                      : "bg-slate-950/50 border-slate-800 text-slate-300 hover:border-slate-700"
                  }`}
                >
                  <span
                    className="w-6 h-8 rounded-md shrink-0 border border-white/15"
                    style={{ background: t.grad }}
                  />
                  <span className="text-xs font-bold truncate">{t.name}</span>
                </button>
              );
            })}
          </div>
        </div>
      </div>
    </div>
  );
}
