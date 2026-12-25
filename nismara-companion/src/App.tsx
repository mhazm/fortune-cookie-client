import { useState, useEffect, useMemo, useCallback } from "react";
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import { check, Update } from "@tauri-apps/plugin-updater";
import { relaunch } from "@tauri-apps/plugin-process";
import { openUrl } from "@tauri-apps/plugin-opener";
import packageJson from "../package.json";
import { PhoneCustomizationSection } from "./PhoneCustomizationSection";
import { CabinHudSettingsSection } from "./components/CabinHudSettingsSection";
import {
  LayoutGrid,
  User,
  Newspaper,
  ScrollText,
  Trophy,
  Settings as SettingsIcon,
  Headphones,
  CheckCircle2,
  AlertCircle,
  Download,
  ExternalLink,
  X,
  ShieldCheck,
  FolderSync,
  FolderOpen,
  Save,
  RefreshCw,
  Sparkles,
  ShieldAlert,
  Calendar,
  BookOpen,
  Gift,
  Copy,
  Check,
  Play,
  Coins,
  Truck,
  ArrowRight,
  Fuel,
  Ticket,
  PackageCheck,
  Warehouse,
} from "lucide-react";
import ChangelogView, {
  type ChangelogEntryItem,
  type EntriesByProduct,
} from "./components/ChangelogView";

interface GameInfo {
  id: string;
  name: string;
  steam_app_id: number;
  is_installed: boolean;
  game_path: string;
  exe_path: string;
  plugin_dir: string;
  plugin_installed: boolean;
  plugin_path: string;
  user_data_dir: string;
  config_path: string;
  is_running: boolean;
  plugin_outdated: boolean;
}

interface SystemStatus {
  companion_version: string;
  plugin_version?: string;
  os_platform: string;
  steam_installed: boolean;
  steam_path: string;
  games: GameInfo[];
  gatekeeper_active: boolean;
}

interface PluginUpdateInfo {
  available: boolean;
  current_version: string;
  latest_version: string;
  notes: string;
  pub_date: string;
  requires_companion_update: boolean;
  min_companion_version?: string | null;
  download_size_bytes: number;
}

interface PluginApplyResult {
  updated: boolean;
  version: string;
  web_ui_updated: boolean;
  sync_reports: string[];
  sync_warnings?: string[];
}

interface SystemPrereqStatus {
  vc_redist_ok: boolean;
  vc_redist_version?: string | null;
  needs_install: boolean;
  platform: string;
}

interface InstallPrereqResult {
  installed: boolean;
  reboot_recommended: boolean;
  status: SystemPrereqStatus;
}

interface PluginConfigPayload {
  has_token: boolean;
  token_preview: string;
  ets2_config_path: string;
  ats_config_path: string;
}

interface OngoingJobData {
  jobId: string;
  tracker?: string;
  jobCategory?: string;
  totalPassengers?: number;
  stops?: Array<{ name: string; realTimeEnd?: string | null }>;
  game?: string;
  gameMode?: string;
  sourceCity: string;
  destinationCity: string;
  cargoName: string;
  plannedDistanceKm?: number;
  lockedCargoPrice?: number;
  isSpecialContract?: boolean;
  checkpoint?: {
    drivenDistanceKm?: number;
    fuelUsedLiters?: number;
    accumVehicleDamage?: number;
    accumTrailerDamage?: number;
    accumCargoDamage?: number;
    currentStage?: number;
    passengerSatisfaction?: number;
  } | null;
}

interface LastCompletedJobData {
  jobId: string;
  tracker?: string;
  jobCategory?: string;
  totalPassengers?: number;
  passengerSatisfaction?: number | null;
  game?: string;
  sourceCity: string;
  destinationCity: string;
  cargoName: string;
  distanceKm: number;
  revenue: number;
  xp?: number;
  deliveredAt?: string;
}

interface FleetItem {
  id: string;
  fleetNumber: string;
  fleetName: string;
  brandName?: string;
  modelName?: string;
  odometer: number;
  photoUrl?: string;
  status: string;
  wear?: {
    unfixEngine?: number;
    unfixTransmission?: number;
    unfixBrakes?: number;
    unfixTires?: number;
  };
}

interface GarageData {
  fleetSlot?: number;
  fleetSlotUsed?: number;
  fuelCapacity?: number;
  fuelStock?: number;
  safeboxLevel?: number;
  safeboxStock?: number;
}

interface PendingOfflineJobSummary {
  client_job_uuid: string;
  game_id: string;
  job_category: string;
  source_city: string;
  destination_city: string;
  cargo_name: string;
  distance_km: number;
  end_event: string;
  ended_at_sec: number;
  file_name: string;
}

interface OfflineSyncReport {
  total: number;
  synced: number;
  failed: number;
  quarantined: number;
  skipped_game_running: boolean;
  skipped_locked: boolean;
  remaining: number;
  last_error: string;
}

interface DriverProfileData {
  name: string;
  truckyRank: string;
  discordId?: string;
  image?: string;
  steamId?: string;
  level: number;
  xp: number;
  totalNC: number;
  penaltyPoints: number;
  safeboxTickets: number;
  garage?: GarageData | null;
  fleets: FleetItem[];
  ongoingJob?: OngoingJobData | null;
  lastCompletedJob?: LastCompletedJobData | null;
}

interface SanityArticle {
  _id: string;
  title: string;
  slug?: { current: string };
  publishedAt: string;
  mainImage?: {
    asset?: {
      _ref?: string;
    };
  };
  author?: {
    name?: string;
    image?: any;
  } | null;
  categories?: Array<{ title: string }>;
  seoDescription?: string;
  body?: any[];
}

function getSanityImageUrl(ref?: string): string | null {
  if (!ref) return null;
  const parts = ref.split("-");
  if (parts.length < 4) return null;
  const id = parts[1];
  const dimensions = parts[2];
  const ext = parts[3];
  return `https://cdn.sanity.io/images/yi1d1k89/production/${id}-${dimensions}.${ext}`;
}

function extractBlockText(body?: any[]): string {
  if (!body || !Array.isArray(body)) return "";
  return body
    .filter((b) => b && b._type === "block" && Array.isArray(b.children))
    .map((b) => b.children.map((c: any) => c.text || "").join(""))
    .filter(Boolean)
    .join("\n\n");
}

function formatNewsDate(dateStr: string): string {
  try {
    const d = new Date(dateStr);
    if (isNaN(d.getTime())) return dateStr;
    return d.toLocaleDateString("id-ID", {
      day: "numeric",
      month: "short",
      year: "numeric",
    });
  } catch {
    return dateStr;
  }
}

function getCategoryColor(category?: string): string {
  const cat = (category || "").toUpperCase();
  if (cat.includes("UPDATE") || cat.includes("PATCH")) {
    return "bg-blue-500/20 text-blue-300 border-blue-500/30";
  }
  if (cat.includes("CONVOY") || cat.includes("EVENT")) {
    return "bg-emerald-500/20 text-emerald-300 border-emerald-500/30";
  }
  if (cat.includes("TRANSPORT") || cat.includes("LOGISTICS")) {
    return "bg-purple-500/20 text-purple-300 border-purple-500/30";
  }
  if (cat.includes("POLICY") || cat.includes("RULES") || cat.includes("ATURAN")) {
    return "bg-amber-500/20 text-amber-300 border-amber-500/30";
  }
  return "bg-sky-500/20 text-sky-300 border-sky-500/30";
}

interface EventQuest {
  questId: string;
  title: string;
  description: string;
  type: string;
  target: number;
  rewardTickets: number;
}

interface EventPrize {
  tier: number;
  tierTitle: string;
  winnerCount?: number;
  rewards: Array<{
    type: string;
    title: string;
    amount?: number;
  }>;
}

interface EventFeedItem {
  id: string;
  type: "CONTRACT" | "COUPON" | "GIVEAWAY" | "NC_EVENT";
  typeLabel: string;
  title: string;
  description?: string;
  company?: string;
  couponCode?: string;
  rewardType?: string;
  startDate?: string | null;
  endDate?: string | null;
  status?: string;
  isActive: boolean;
  isScheduled?: boolean;
  imageUrl?: string | null;
  badgeColor: string;
  stats?: {
    completedContracts?: number;
    totalNCEarned?: number;
    totalDistanceKm?: number;
    totalMassTons?: number;
  };
  quests?: EventQuest[];
  prizes?: EventPrize[];
}

interface EventsApiResponse {
  success: boolean;
  data: {
    feed: EventFeedItem[];
  };
}

const APP_VERSION = packageJson.version || "1.0.6-beta";

export default function App() {
  const [activeTab, setActiveTab] = useState<
    "games" | "account" | "news" | "changelog" | "events" | "settings"
  >("games");
  const [systemStatus, setSystemStatus] = useState<SystemStatus | null>(null);
  const [driverProfile, setDriverProfile] = useState<DriverProfileData | null>(null);
  const [loadingAction, setLoadingAction] = useState<string | null>(null);
  const [statusToast, setStatusToast] = useState<{ message: string; isError: boolean } | null>(null);
  const [showAboutModal, setShowAboutModal] = useState(false);

  // News State & News Ticker
  const [articles, setArticles] = useState<SanityArticle[]>([]);
  const [newsLoading, setNewsLoading] = useState(false);
  const [newsError, setNewsError] = useState<string | null>(null);
  const [selectedCategory, setSelectedCategory] = useState<string>("ALL");
  const [readingArticle, setReadingArticle] = useState<SanityArticle | null>(null);
  const [tickerIndex, setTickerIndex] = useState(0);

  // Events State
  const [eventsFeed, setEventsFeed] = useState<EventFeedItem[]>([]);
  const [eventsLoading, setEventsLoading] = useState(false);
  const [eventsError, setEventsError] = useState<string | null>(null);
  const [selectedEventType, setSelectedEventType] = useState<string>("ALL");
  const [selectedEventDetail, setSelectedEventDetail] = useState<EventFeedItem | null>(null);
  const [copiedCouponCode, setCopiedCouponCode] = useState<string | null>(null);

  // Changelog State (MongoDB `changelogs`: Website Transport, Bot Natasya, Nismara Companion)
  const [changelogByProduct, setChangelogByProduct] = useState<EntriesByProduct>({
    web: [],
    natasya: [],
    tracker: [],
  });
  const [loadingChangelog, setLoadingChangelog] = useState(false);

  // Auto-Updater State
  const [updateChecking, setUpdateChecking] = useState(false);
  const [availableUpdate, setAvailableUpdate] = useState<Update | null>(null);
  const [showUpdateModal, setShowUpdateModal] = useState(false);
  const [updateDownloading, setUpdateDownloading] = useState(false);
  const [downloadProgress, setDownloadProgress] = useState<{ downloaded: number; total: number } | null>(null);
  const [availablePluginUpdate, setAvailablePluginUpdate] = useState<PluginUpdateInfo | null>(null);
  const [showPluginUpdateModal, setShowPluginUpdateModal] = useState(false);
  const [pluginUpdating, setPluginUpdating] = useState(false);
  const [systemPrereqs, setSystemPrereqs] = useState<SystemPrereqStatus | null>(null);
  const [installingPrereqs, setInstallingPrereqs] = useState(false);
  const [serverVersionAlert, setServerVersionAlert] = useState<{
    minVersion: string;
    latestVersion: string;
    downloadUrl: string;
  } | null>(null);

  // Driver Session, Discord OAuth2 & Executable Path State (raw token never stored in JS/localStorage)
  const [authChecking, setAuthChecking] = useState(true);
  const [hasDriverToken, setHasDriverToken] = useState(false);
  const [discordLoginPending, setDiscordLoginPending] = useState(false);
  const [discordSessionId, setDiscordSessionId] = useState<string | null>(null);
  const [discordRejected, setDiscordRejected] = useState<{ message: string; inviteUrl: string } | null>(null);
  const [discordRpcEnabled, setDiscordRpcEnabled] = useState(true);
  const [customEts2Path, setCustomEts2Path] = useState(() => localStorage.getItem("nsm_ets2_path") || "");
  const [customAtsPath, setCustomAtsPath] = useState(() => localStorage.getItem("nsm_ats_path") || "");
  const [customTruckersMpPath, setCustomTruckersMpPath] = useState(() => localStorage.getItem("nsm_truckersmp_path") || "");
  const [customHaulMpPath, setCustomHaulMpPath] = useState(() => localStorage.getItem("nsm_haulmp_path") || "");
  const [customEts2HomeDir, setCustomEts2HomeDir] = useState("");
  const [customAtsHomeDir, setCustomAtsHomeDir] = useState("");
  const [detectedHomeInfo, setDetectedHomeInfo] = useState<{
    ets2_effective_home: string;
    ats_effective_home: string;
    ets2_home_valid: boolean;
    ats_home_valid: boolean;
  } | null>(null);
  const [hideToTrayOnLaunch, setHideToTrayOnLaunch] = useState(() => localStorage.getItem("nsm_tray_on_launch") === "true");
  const [settingsSubTab, setSettingsSubTab] = useState<"general" | "hud" | "phone">("general");
  const [pendingOfflineJobs, setPendingOfflineJobs] = useState<PendingOfflineJobSummary[]>([]);
  const [syncingOfflineJobs, setSyncingOfflineJobs] = useState(false);

  const refreshPendingOfflineJobs = useCallback(async () => {
    try {
      const list = await invoke<PendingOfflineJobSummary[]>("get_pending_offline_jobs");
      setPendingOfflineJobs(Array.isArray(list) ? list : []);
    } catch {
      // ignore on non-Tauri preview
    }
  }, []);

  const handleSyncPendingOfflineJobs = async () => {
    if (syncingOfflineJobs) return;
    setSyncingOfflineJobs(true);
    try {
      const report = await invoke<OfflineSyncReport>("sync_pending_offline_jobs");
      await refreshPendingOfflineJobs();
      if (report.synced > 0) {
        notify(
          `${report.synced} perjalanan offline berhasil dikirim ke server Nismara.`
        );
        fetchDriverProfile();
      } else if (report.skipped_locked) {
        notify("Pengiriman data sedang berjalan di dalam game.");
      } else if (report.failed > 0) {
        console.warn("[OfflineSync] failed:", report.last_error);
        notify(
          "Gagal mengirim riwayat perjalanan. Periksa koneksi internet Anda lalu coba lagi.",
          true
        );
      } else if (report.quarantined > 0) {
        notify(
          `${report.quarantined} riwayat perjalanan tidak dapat diproses karena datanya rusak.`,
          true
        );
      }
    } catch (err: any) {
      console.warn("[OfflineSync] error:", err);
      notify("Gagal mengirim riwayat perjalanan offline. Coba lagi beberapa saat.", true);
    } finally {
      setSyncingOfflineJobs(false);
    }
  };

  // Toast
  const notify = (message: string, isError = false) => {
    setStatusToast({ message, isError });
    setTimeout(() => {
      setStatusToast(null);
    }, 4500);
  };

  // Query system status
  const refreshSystemStatus = async (overrides?: {
    ets2?: string;
    ats?: string;
    truckersmp?: string;
    haulmp?: string;
  }) => {
    const ePath = overrides?.ets2 !== undefined ? overrides.ets2 : customEts2Path;
    const aPath = overrides?.ats !== undefined ? overrides.ats : customAtsPath;
    const tmpPath =
      overrides?.truckersmp !== undefined ? overrides.truckersmp : customTruckersMpPath;
    const hmpPath = overrides?.haulmp !== undefined ? overrides.haulmp : customHaulMpPath;
    try {
      const res = await invoke<SystemStatus>("get_system_status", {
        customEts2Path: ePath.trim() || null,
        customAtsPath: aPath.trim() || null,
        customTruckersmpPath: tmpPath.trim() || null,
        customHaulmpPath: hmpPath.trim() || null,
      });
      setSystemStatus(res);
    } catch (err: any) {
      console.error("Failed to query system status:", err);
    }
  };

  // Fetch driver profile via signed Rust backend (handles both json.driver and json.data)
  const fetchDriverProfile = async () => {
    try {
      const json = await invoke<any>("fetch_driver_profile");
      if (json?.success) {
        const d = json.driver || json.data?.driver || json.data?.user || json.data || {};
        setDriverProfile({
          name: d.name || "Driver Nismara",
          truckyRank: d.truckyRank || "Driver",
          discordId: d.discordId,
          image: d.image || d.discordAvatar,
          steamId: d.steamId,
          level: d.level ?? 1,
          xp: d.xp ?? 0,
          totalNC: d.totalNC ?? d.nc ?? 0,
          penaltyPoints: d.penaltyPoints ?? d.points ?? 0,
          safeboxTickets: d.safeboxTickets ?? d.garage?.safeboxStock ?? 0,
          garage: d.garage || null,
          fleets: Array.isArray(d.fleets) ? d.fleets : [],
          ongoingJob: d.ongoingJob || null,
          lastCompletedJob: d.lastCompletedJob || null,
        });
      }
    } catch (err) {
      console.warn("Could not fetch driver profile:", err);
    }
  };

  // Check Windows System Prerequisites (Microsoft Visual C++ 2015-2022 Redistributable x64)
  const checkSystemPrereqs = async () => {
    try {
      const res = await invoke<SystemPrereqStatus>("check_system_prereqs");
      setSystemPrereqs(res);
    } catch (err) {
      console.warn("[Prereqs] check error:", err);
    }
  };

  // 1-Click Install Microsoft Visual C++ 2015-2022 Redistributable (x64)
  const handleInstallVcRedist = async () => {
    if (installingPrereqs) return;
    setInstallingPrereqs(true);
    try {
      const res = await invoke<InstallPrereqResult>("install_vc_redist");
      setSystemPrereqs(res.status);
      if (res.reboot_recommended) {
        notify("Komponen sistem berhasil dipasang. Restart komputer Anda agar perubahan aktif penuh.");
      } else if (res.status.vc_redist_ok) {
        notify("Komponen sistem berhasil dipasang. Companion Phone siap digunakan.");
      } else {
        notify("Pemasangan selesai. Coba restart komputer Anda jika peringatan masih muncul.");
      }
    } catch (err: any) {
      console.warn("[Prereqs] install error:", err);
      const msg = typeof err === "string" ? err : err?.message;
      notify(msg || "Gagal memasang komponen sistem. Silakan coba lagi.", true);
    } finally {
      setInstallingPrereqs(false);
    }
  };

  // Check In-Game Plugin Updates (independent channel from Companion desktop installer)
  const checkForPluginUpdates = async (openModalIfAvailable = true): Promise<PluginUpdateInfo | null> => {
    try {
      const info = await invoke<PluginUpdateInfo>("check_plugin_update");
      if (info?.available) {
        setAvailablePluginUpdate(info);
        if (openModalIfAvailable) {
          setShowPluginUpdateModal(true);
        }
        return info;
      }
      setAvailablePluginUpdate(null);
      return info;
    } catch (err: any) {
      console.warn("[PluginUpdater] check error:", err);
      return null;
    }
  };

  // Apply In-Game Plugin Update after user confirmation
  const handleApplyPluginUpdate = async () => {
    if (pluginUpdating) return;
    setPluginUpdating(true);
    try {
      const res = await invoke<PluginApplyResult>("apply_plugin_update", {
        customEts2Path: customEts2Path || null,
        customAtsPath: customAtsPath || null,
      });
      setShowPluginUpdateModal(false);
      setAvailablePluginUpdate(null);
      if (Array.isArray(res.sync_warnings) && res.sync_warnings.length > 0) {
        notify(
          `Update tracker v${res.version} sudah diunduh, tetapi belum tersalin ke folder game: ${res.sync_warnings[0]}`,
          true
        );
      } else {
        notify(`Tracker in-game berhasil di-update ke v${res.version}.`);
      }
      await refreshSystemStatus();
    } catch (err: any) {
      console.warn("[PluginUpdater] apply error:", err);
      const msg = typeof err === "string" ? err : err?.message;
      notify(
        msg || "Gagal memasang update tracker. Pastikan game sudah ditutup lalu coba lagi.",
        true
      );
    } finally {
      setPluginUpdating(false);
    }
  };

  // Check Updates (Desktop Companion + In-Game Plugin)
  const checkForUpdates = async (manual = false) => {
    setUpdateChecking(true);
    let appUpdateFound = false;
    let appCheckFailed = false;
    try {
      const update = await check();
      if (update?.available) {
        appUpdateFound = true;
        setAvailableUpdate(update);
        setShowUpdateModal(true);
        if (manual) notify(`Update aplikasi v${update.version} tersedia.`);
      } else {
        setAvailableUpdate(null);
      }
    } catch (err: any) {
      console.warn("Tauri updater check error:", err);
      const errMsg = String(err?.message || err);
      if (errMsg.includes("404") || errMsg.includes("Could not fetch a valid release JSON")) {
        setAvailableUpdate(null);
      } else if (errMsg.includes("fallback platforms")) {
        appCheckFailed = true;
        if (manual) {
          notify(
            "Update otomatis belum tersedia untuk perangkat ini. Unduh versi terbaru di transport.nismara.web.id/dashboard/tracker.",
            true
          );
        }
      } else {
        appCheckFailed = true;
      }
    }

    const pluginInfo = await checkForPluginUpdates(!appUpdateFound);
    if (!appUpdateFound) {
      if (pluginInfo?.available) {
        if (manual) notify(`Update tracker v${pluginInfo.latest_version} tersedia.`);
      } else if (pluginInfo?.requires_companion_update) {
        if (manual) {
          notify(
            "Update tracker membutuhkan versi Nismara Companion terbaru. Update aplikasi dulu.",
            true
          );
        }
      } else if (manual && !appCheckFailed) {
        notify("Aplikasi dan tracker in-game sudah versi terbaru.");
      } else if (manual && appCheckFailed) {
        notify("Gagal cek update. Periksa koneksi internet Anda lalu coba lagi.", true);
      }
    }

    setUpdateChecking(false);
  };

  // Check Server Version Alert
  const checkServerVersion = async () => {
    try {
      const data = await invoke<any>("fetch_tracker_version");
      if (data?.success && data?.minVersion) {
        const parseVer = (v: string) => v.split(".").map((n) => parseInt(n, 10) || 0);
        const [sMaj, sMin, sPat] = parseVer(data.minVersion);
        const [cMaj, cMin, cPat] = parseVer(APP_VERSION);
        const isOutdated =
          cMaj < sMaj ||
          (cMaj === sMaj && cMin < sMin) ||
          (cMaj === sMaj && cMin === sMin && cPat < sPat);
        if (isOutdated) {
          setServerVersionAlert({
            minVersion: data.minVersion,
            latestVersion: data.latestVersion || data.minVersion,
            downloadUrl:
              data.downloadUrl || "https://transport.nismara.web.id/dashboard/tracker",
          });
        } else {
          setServerVersionAlert(null);
        }
      }
    } catch {
      // ignore
    }
  };

  // Auto Sync Plugins
  const handleAutoSyncPlugins = async (silent = false) => {
    try {
      const reports = await invoke<string[]>("auto_sync_plugins", {
        customEts2Path: customEts2Path.trim() || null,
        customAtsPath: customAtsPath.trim() || null,
      });
      if (!silent) {
        const warning = Array.isArray(reports)
          ? reports.find((r) => /gagal|belum terdeteksi|sedang berjalan/i.test(r))
          : undefined;
        if (warning) {
          notify(warning, true);
        } else {
          notify("Tracker in-game berhasil di-sync.");
        }
      }
      refreshSystemStatus();
    } catch (err: any) {
      console.warn("[PluginSync] error:", err);
      if (!silent) notify("Gagal sync tracker in-game. Pastikan game sudah ditutup lalu coba lagi.", true);
    }
  };

  // Apply update
  const handleApplyUpdate = async () => {
    if (!availableUpdate) return;
    setUpdateDownloading(true);
    try {
      // Unlock RunEvent::ExitRequested so Windows NSIS installer & relaunch() can cleanly exit tray process
      await invoke("prepare_for_update", { allow: true }).catch(() => {});
      let downloadedBytes = 0;
      let totalBytes = 0;
      await availableUpdate.downloadAndInstall((event) => {
        if (event.event === "Started") {
          totalBytes = event.data.contentLength || 0;
        } else if (event.event === "Progress") {
          downloadedBytes += event.data.chunkLength;
          setDownloadProgress({ downloaded: downloadedBytes, total: totalBytes });
        } else if (event.event === "Finished") {
          notify("Update selesai diunduh. Merestart aplikasi...");
        }
      });
      setTimeout(async () => {
        await relaunch();
      }, 1200);
    } catch (err: any) {
      invoke("prepare_for_update", { allow: false }).catch(() => {});
      console.warn("[Updater] download error:", err);
      notify("Gagal mengunduh update. Periksa koneksi internet Anda lalu coba lagi.", true);
      setUpdateDownloading(false);
    }
  };

  // Fetch Sanity News via signed Rust backend
  const fetchSanityArticles = async (forceRefresh = false) => {
    setNewsLoading(true);
    setNewsError(null);
    try {
      const json = await invoke<any>("fetch_tracker_news", { forceRefresh });
      const list: SanityArticle[] = Array.isArray(json?.articles)
        ? json.articles
        : Array.isArray(json?.data)
        ? json.data
        : Array.isArray(json?.result)
        ? json.result
        : Array.isArray(json)
        ? json
        : [];

      if (list.length > 0) {
        setArticles(list);
      } else {
        setNewsError("Belum ada berita saat ini.");
      }
    } catch (err: any) {
      console.error("[News] Failed to load news:", err);
      setNewsError("Gagal memuat berita. Periksa koneksi internet Anda lalu coba lagi.");
    } finally {
      setNewsLoading(false);
    }
  };

  const availableCategories = useMemo(() => {
    const cats = new Set<string>();
    articles.forEach((a) => {
      a.categories?.forEach((c) => {
        if (c.title) cats.add(c.title);
      });
    });
    return ["ALL", ...Array.from(cats)];
  }, [articles]);

  const filteredArticles = useMemo(() => {
    if (selectedCategory === "ALL") return articles;
    return articles.filter((a) => a.categories?.some((c) => c.title === selectedCategory));
  }, [articles, selectedCategory]);

  // Fetch Events via signed Rust backend
  const fetchTrackerEvents = async () => {
    setEventsLoading(true);
    setEventsError(null);
    try {
      const json: EventsApiResponse = await invoke<EventsApiResponse>("fetch_tracker_events");
      if (json?.success && json?.data?.feed) {
        setEventsFeed(json.data.feed);
      } else {
        setEventsError("Belum ada event saat ini.");
      }
    } catch (err: any) {
      console.error("[Events] Failed to load events:", err);
      setEventsError("Gagal memuat daftar event. Periksa koneksi internet Anda lalu coba lagi.");
    } finally {
      setEventsLoading(false);
    }
  };

  const filteredEvents = useMemo(() => {
    if (selectedEventType === "ALL") return eventsFeed;
    return eventsFeed.filter((e) => e.type === selectedEventType);
  }, [eventsFeed, selectedEventType]);

  const handleCopyCouponCode = (code: string) => {
    navigator.clipboard.writeText(code);
    setCopiedCouponCode(code);
    notify(`Kode kupon "${code}" disalin.`);
    setTimeout(() => setCopiedCouponCode(null), 3000);
  };

  // Launch Client
  const handleLaunchClient = async (clientId: string) => {
    setLoadingAction(`launch_${clientId}`);
    try {
      let customPath: string | null = null;
      if (clientId === "ets2") customPath = customEts2Path.trim() || null;
      else if (clientId === "ats") customPath = customAtsPath.trim() || null;
      else if (clientId === "truckersmp") customPath = customTruckersMpPath.trim() || null;
      else if (clientId === "haulmp") customPath = customHaulMpPath.trim() || null;

      await invoke<string>("launch_client", {
        clientId,
        customPath,
        customEts2Path: customEts2Path.trim() || null,
        customAtsPath: customAtsPath.trim() || null,
      });
      notify(`Membuka ${clientId.toUpperCase()}...`);

      if (hideToTrayOnLaunch) {
        await invoke("hide_to_tray").catch(() => {});
      }
      setTimeout(() => refreshSystemStatus(), 2500);
    } catch (err: any) {
      console.warn("[Launch] error:", err);
      notify("Gagal membuka game. Periksa lokasi folder game di menu Pengaturan.", true);
    } finally {
      setLoadingAction(null);
    }
  };

  const handleInstallPlugin = async (gameId: string) => {
    setLoadingAction(`install_${gameId}`);
    const customPath = gameId === "ets2" ? customEts2Path : customAtsPath;
    try {
      await invoke<string>("install_plugin", {
        gameId,
        customGamePath: customPath.trim() || null,
      });
      await invoke<PluginConfigPayload>("save_plugin_config", {
        driverToken: null,
      }).catch(() => {});
      notify("Tracker in-game berhasil dipasang.");
      refreshSystemStatus();
    } catch (err: any) {
      console.warn("[InstallPlugin] error:", err);
      notify("Gagal memasang tracker in-game. Pastikan game sudah ditutup dan lokasi folder sudah benar.", true);
    } finally {
      setLoadingAction(null);
    }
  };

  // Load centralized Game Home Directories from data/config.dat
  const refreshGameHomeDirs = useCallback(async () => {
    try {
      const res = await invoke<{
        ets2_custom_home: string;
        ats_custom_home: string;
        ets2_effective_home: string;
        ats_effective_home: string;
        ets2_home_valid: boolean;
        ats_home_valid: boolean;
      }>("get_game_home_dirs");
      setCustomEts2HomeDir(res.ets2_custom_home || "");
      setCustomAtsHomeDir(res.ats_custom_home || "");
      setDetectedHomeInfo({
        ets2_effective_home: res.ets2_effective_home,
        ats_effective_home: res.ats_effective_home,
        ets2_home_valid: res.ets2_home_valid,
        ats_home_valid: res.ats_home_valid,
      });
    } catch {
      // ignore on non-Tauri preview
    }
  }, []);

  useEffect(() => {
    refreshGameHomeDirs();
    refreshPendingOfflineJobs();
    const timer = setInterval(() => {
      refreshPendingOfflineJobs();
    }, 30000);
    return () => clearInterval(timer);
  }, [refreshGameHomeDirs, refreshPendingOfflineJobs]);

  // Native File Picker for .exe (TruckersMP / HaulMP)
  const handleBrowseExecutable = async (key: "ets2" | "ats" | "truckersmp" | "haulmp") => {
    const titleMap = {
      ets2: "Pilih aplikasi Euro Truck Simulator 2 (eurotrucks2.exe)",
      ats: "Pilih aplikasi American Truck Simulator (amtrucks.exe)",
      truckersmp: "Pilih aplikasi TruckersMP Launcher (TruckersMP-Launcher.exe)",
      haulmp: "Pilih aplikasi HaulMP (HaulMP.exe)",
    };
    try {
      const selected = await invoke<string | null>("select_executable_file", {
        title: titleMap[key],
      });
      if (selected) {
        if (key === "ets2") {
          setCustomEts2Path(selected);
          localStorage.setItem("nsm_ets2_path", selected);
        } else if (key === "ats") {
          setCustomAtsPath(selected);
          localStorage.setItem("nsm_ats_path", selected);
        } else if (key === "truckersmp") {
          setCustomTruckersMpPath(selected);
          localStorage.setItem("nsm_truckersmp_path", selected);
        } else if (key === "haulmp") {
          setCustomHaulMpPath(selected);
          localStorage.setItem("nsm_haulmp_path", selected);
        }
        notify(`Lokasi ${key.toUpperCase()} berhasil dipilih: ${selected}`);
        refreshSystemStatus({
          ets2: key === "ets2" ? selected : customEts2Path.trim(),
          ats: key === "ats" ? selected : customAtsPath.trim(),
          truckersmp: key === "truckersmp" ? selected : customTruckersMpPath.trim(),
          haulmp: key === "haulmp" ? selected : customHaulMpPath.trim(),
        });
      }
    } catch (err: any) {
      console.warn("[BrowseExecutable] error:", err);
      notify("Gagal memilih file. Coba lagi.", true);
    }
  };

  // Native Folder Picker for Game Install Directory & Game Home Directory (Documents)
  const handleBrowseDirectory = async (
    target: "ets2_install" | "ats_install" | "ets2_home" | "ats_home"
  ) => {
    const titleMap = {
      ets2_install: "Pilih Folder Instalasi Euro Truck Simulator 2",
      ats_install: "Pilih Folder Instalasi American Truck Simulator",
      ets2_home: "Pilih Folder Documents Euro Truck Simulator 2",
      ats_home: "Pilih Folder Documents American Truck Simulator",
    };
    try {
      const selected = await invoke<string | null>("select_directory", {
        title: titleMap[target],
      });
      if (!selected) return;

      if (target === "ets2_install") {
        setCustomEts2Path(selected);
        localStorage.setItem("nsm_ets2_path", selected);
        notify(`Folder instalasi ETS2 dipilih: ${selected}`);
        refreshSystemStatus({ ets2: selected });
      } else if (target === "ats_install") {
        setCustomAtsPath(selected);
        localStorage.setItem("nsm_ats_path", selected);
        notify(`Folder instalasi ATS dipilih: ${selected}`);
        refreshSystemStatus({ ats: selected });
      } else if (target === "ets2_home") {
        setCustomEts2HomeDir(selected);
        const saved = await invoke<{
          ets2_effective_home: string;
          ats_effective_home: string;
          ets2_home_valid: boolean;
          ats_home_valid: boolean;
        }>("save_game_home_dirs", {
          ets2HomeDir: selected,
          atsHomeDir: customAtsHomeDir.trim(),
        });
        setDetectedHomeInfo(saved);
        notify(`Folder Documents ETS2 disimpan: ${selected}`);
        refreshSystemStatus();
      } else if (target === "ats_home") {
        setCustomAtsHomeDir(selected);
        const saved = await invoke<{
          ets2_effective_home: string;
          ats_effective_home: string;
          ets2_home_valid: boolean;
          ats_home_valid: boolean;
        }>("save_game_home_dirs", {
          ets2HomeDir: customEts2HomeDir.trim(),
          atsHomeDir: selected,
        });
        setDetectedHomeInfo(saved);
        notify(`Folder Documents ATS disimpan: ${selected}`);
        refreshSystemStatus();
      }
    } catch (err: any) {
      console.warn("[BrowseDir] error:", err);
      notify("Gagal memilih folder. Coba lagi.", true);
    }
  };

  const handleClearDirectoryField = async (
    target: "ets2_install" | "ats_install" | "ets2_home" | "ats_home" | "truckersmp" | "haulmp"
  ) => {
    try {
      if (target === "ets2_install") {
        setCustomEts2Path("");
        localStorage.removeItem("nsm_ets2_path");
        refreshSystemStatus({ ets2: "" });
      } else if (target === "ats_install") {
        setCustomAtsPath("");
        localStorage.removeItem("nsm_ats_path");
        refreshSystemStatus({ ats: "" });
      } else if (target === "truckersmp") {
        setCustomTruckersMpPath("");
        localStorage.removeItem("nsm_truckersmp_path");
        refreshSystemStatus({ truckersmp: "" });
      } else if (target === "haulmp") {
        setCustomHaulMpPath("");
        localStorage.removeItem("nsm_haulmp_path");
        refreshSystemStatus({ haulmp: "" });
      } else if (target === "ets2_home") {
        setCustomEts2HomeDir("");
        const saved = await invoke<{
          ets2_effective_home: string;
          ats_effective_home: string;
          ets2_home_valid: boolean;
          ats_home_valid: boolean;
        }>("save_game_home_dirs", {
          ets2HomeDir: "",
          atsHomeDir: customAtsHomeDir.trim(),
        });
        setDetectedHomeInfo(saved);
        refreshSystemStatus();
      } else if (target === "ats_home") {
        setCustomAtsHomeDir("");
        const saved = await invoke<{
          ets2_effective_home: string;
          ats_effective_home: string;
          ets2_home_valid: boolean;
          ats_home_valid: boolean;
        }>("save_game_home_dirs", {
          ets2HomeDir: customEts2HomeDir.trim(),
          atsHomeDir: "",
        });
        setDetectedHomeInfo(saved);
        refreshSystemStatus();
      }
      notify("Lokasi folder dikembalikan ke deteksi otomatis.");
    } catch (err: any) {
      console.warn("[ResetDir] error:", err);
      notify("Gagal mengembalikan lokasi folder. Coba lagi.", true);
    }
  };

  const handleSaveDirectories = async () => {
    localStorage.setItem("nsm_ets2_path", customEts2Path.trim());
    localStorage.setItem("nsm_ats_path", customAtsPath.trim());
    localStorage.setItem("nsm_truckersmp_path", customTruckersMpPath.trim());
    localStorage.setItem("nsm_haulmp_path", customHaulMpPath.trim());
    localStorage.setItem("nsm_tray_on_launch", hideToTrayOnLaunch ? "true" : "false");
    try {
      const saved = await invoke<{
        ets2_effective_home: string;
        ats_effective_home: string;
        ets2_home_valid: boolean;
        ats_home_valid: boolean;
      }>("save_game_home_dirs", {
        ets2HomeDir: customEts2HomeDir.trim(),
        atsHomeDir: customAtsHomeDir.trim(),
      });
      setDetectedHomeInfo(saved);
    } catch {
      // non-blocking
    }
    notify("Pengaturan lokasi game berhasil disimpan.");
    refreshSystemStatus({
      ets2: customEts2Path.trim(),
      ats: customAtsPath.trim(),
      truckersmp: customTruckersMpPath.trim(),
      haulmp: customHaulMpPath.trim(),
    });
  };

  const handleStartDiscordLogin = async () => {
    setDiscordRejected(null);
    setDiscordLoginPending(true);
    try {
      const res = await invoke<{ session_id: string; auth_url: string }>("start_discord_login");
      setDiscordSessionId(res.session_id);
      notify("Browser sudah dibuka. Klik Authorize di halaman Discord untuk melanjutkan.");
    } catch (err: any) {
      console.warn("[DiscordLogin] error:", err);
      setDiscordLoginPending(false);
      setDiscordSessionId(null);
      notify("Gagal memulai login Discord. Periksa koneksi internet Anda lalu coba lagi.", true);
    }
  };

  const handleCancelDiscordLogin = () => {
    setDiscordLoginPending(false);
    setDiscordSessionId(null);
  };

  const handleToggleDiscordRpc = async (nextEnabled: boolean) => {
    setDiscordRpcEnabled(nextEnabled);
    try {
      await invoke<boolean>("set_rpc_setting", { enabled: nextEnabled });
      notify(
        nextEnabled
          ? "Status aktivitas Discord diaktifkan saat ETS2/ATS berjalan."
          : "Status aktivitas Discord dinonaktifkan."
      );
    } catch (err: any) {
      console.warn("[DiscordRPC] error:", err);
      setDiscordRpcEnabled(!nextEnabled);
      notify("Gagal menyimpan pengaturan status Discord. Coba lagi.", true);
    }
  };

  const handleClearPluginToken = async () => {
    try {
      localStorage.removeItem("nsm_driver_token");
      const saved = await invoke<PluginConfigPayload>("save_plugin_config", {
        driverToken: "",
      });
      setHasDriverToken(saved.has_token);
      setDriverProfile(null);
      setDiscordRejected(null);
      notify("Anda telah keluar dari akun driver di perangkat ini.");
    } catch (err: any) {
      console.warn("[Logout] error:", err);
      notify("Gagal keluar dari akun. Coba lagi.", true);
    }
  };

  // Poll Discord OAuth2 session status while waiting for browser authorization
  useEffect(() => {
    if (!discordLoginPending || !discordSessionId) return;

    let cancelled = false;
    const startedAt = Date.now();
    const timer = setInterval(async () => {
      if (cancelled) return;
      if (Date.now() - startedAt > 180000) {
        setDiscordLoginPending(false);
        setDiscordSessionId(null);
        notify("Sesi login Discord habis waktu. Silakan coba lagi.", true);
        return;
      }

      try {
        const res = await invoke<{
          status: string;
          driver_name?: string | null;
          has_token: boolean;
          error_code?: string | null;
          discord_invite_url?: string | null;
          message?: string | null;
        }>("poll_discord_login", { sessionId: discordSessionId });

        if (cancelled) return;

        if (res.status === "completed" && res.has_token) {
          setDiscordLoginPending(false);
          setDiscordSessionId(null);
          setDiscordRejected(null);
          setHasDriverToken(true);
          fetchDriverProfile();
          notify(`Berhasil masuk sebagai ${res.driver_name || "Driver Nismara"}.`);
        } else if (res.status === "rejected") {
          setDiscordLoginPending(false);
          setDiscordSessionId(null);
          setDiscordRejected({
            message:
              res.message ||
              "Akun Discord Anda belum terdaftar sebagai Driver resmi Nismara Transport.",
            inviteUrl: res.discord_invite_url || "https://link.nismara.web.id/discord",
          });
          notify("Akses ditolak: khusus Driver resmi Nismara Transport.", true);
        } else if (res.status === "cancelled" || res.status === "expired" || res.status === "failed") {
          setDiscordLoginPending(false);
          setDiscordSessionId(null);
          if (res.status === "cancelled") {
            notify("Login Discord dibatalkan.", true);
          } else {
            notify("Sesi login Discord berakhir. Silakan coba lagi.", true);
          }
        }
      } catch (err) {
        console.warn("Discord login poll warning:", err);
      }
    }, 2000);

    return () => {
      cancelled = true;
      clearInterval(timer);
    };
  }, [discordLoginPending, discordSessionId]);

  // Startup lifecycle
  useEffect(() => {
    localStorage.removeItem("nsm_driver_token");
    invoke<PluginConfigPayload>("get_plugin_config")
      .then((cfg) => {
        setHasDriverToken(cfg.has_token);
        if (cfg.has_token) {
          fetchDriverProfile();
        }
        checkServerVersion();
      })
      .catch((err) => {
        console.warn("Could not load initial plugin config:", err);
        checkServerVersion();
      })
      .finally(() => {
        setAuthChecking(false);
      });

    invoke<boolean>("get_rpc_setting")
      .then((enabled) => setDiscordRpcEnabled(Boolean(enabled)))
      .catch(() => {});

    checkForUpdates(false);
    checkSystemPrereqs();
    handleAutoSyncPlugins(true);
    fetchSanityArticles();
    fetchTrackerEvents();
  }, []);

  useEffect(() => {
    let lastCloudRefreshMs = Date.now();
    let unlistenVisibility: (() => void) | null = null;

    const checkWindowReallyActive = async (): Promise<boolean> => {
      if (document.hidden) return false;
      try {
        return await invoke<boolean>("is_window_active");
      } catch {
        return !document.hidden;
      }
    };

    const triggerCloudRefreshIfVisible = async (forceMinGapMs = 15000) => {
      if (!hasDriverToken) return;
      if (!(await checkWindowReallyActive())) return;
      const nowMs = Date.now();
      if (nowMs - lastCloudRefreshMs < forceMinGapMs) return;
      lastCloudRefreshMs = nowMs;
      fetchDriverProfile();
    };

    refreshSystemStatus();
    const localTimer = setInterval(async () => {
      if (await checkWindowReallyActive()) {
        refreshSystemStatus();
      }
    }, 6000);

    // Pause cloud polling completely while hidden in System Tray or minimized (0 idle server load)
    const cloudTimer = setInterval(async () => {
      if (!hasDriverToken) return;
      if (await checkWindowReallyActive()) {
        lastCloudRefreshMs = Date.now();
        fetchDriverProfile();
      }
    }, 60000);

    const handleVisibilityOrFocus = () => {
      if (!document.hidden) {
        void triggerCloudRefreshIfVisible(15000);
      }
    };

    listen<boolean>("companion-visibility", (event) => {
      if (Boolean(event.payload)) {
        refreshSystemStatus();
        void triggerCloudRefreshIfVisible(15000);
      }
    })
      .then((unlisten) => {
        unlistenVisibility = unlisten;
      })
      .catch(() => {});

    document.addEventListener("visibilitychange", handleVisibilityOrFocus);
    window.addEventListener("focus", handleVisibilityOrFocus);

    return () => {
      clearInterval(localTimer);
      clearInterval(cloudTimer);
      if (unlistenVisibility) unlistenVisibility();
      document.removeEventListener("visibilitychange", handleVisibilityOrFocus);
      window.removeEventListener("focus", handleVisibilityOrFocus);
    };
  }, [customEts2Path, customAtsPath, customTruckersMpPath, customHaulMpPath, hasDriverToken]);

  // Rotate News Ticker every 8s
  useEffect(() => {
    if (articles.length <= 1) return;
    const tickerTimer = setInterval(() => {
      setTickerIndex((prev) => (prev + 1) % articles.length);
    }, 8000);
    return () => clearInterval(tickerTimer);
  }, [articles]);

  const activeEventsCount = useMemo(() => {
    return eventsFeed.filter((ev) => ev.isActive).length;
  }, [eventsFeed]);

  const fetchChangelog = useCallback(async (fresh = false) => {
    setLoadingChangelog(true);
    try {
      let json: any = null;
      try {
        json = await invoke<any>("fetch_tracker_changelog", { fresh });
      } catch {
        // Graceful fallback to public web transport API if VPS has not pulled the new route yet
        const res = await fetch("https://transport.nismara.web.id/api/changelog", {
          cache: "no-store",
        });
        if (res.ok) json = await res.json();
      }

      if (json?.success) {
        if (json.entriesByProduct) {
          setChangelogByProduct({
            web: Array.isArray(json.entriesByProduct.web) ? json.entriesByProduct.web : [],
            natasya: Array.isArray(json.entriesByProduct.natasya) ? json.entriesByProduct.natasya : [],
            tracker: Array.isArray(json.entriesByProduct.tracker) ? json.entriesByProduct.tracker : [],
          });
        } else if (Array.isArray(json.entries)) {
          const grouped: EntriesByProduct = { web: [], natasya: [], tracker: [] };
          for (const item of json.entries as ChangelogEntryItem[]) {
            if (item.product === "web" || item.product === "natasya" || item.product === "tracker") {
              grouped[item.product].push(item);
            }
          }
          setChangelogByProduct(grouped);
        }
      }
    } catch {
      // Non-blocking
    } finally {
      setLoadingChangelog(false);
    }
  }, []);

  useEffect(() => {
    fetchChangelog(false);
  }, [fetchChangelog]);

  // Detected installed clients split into Singleplayer (ETS2, ATS) and Multiplayer (TruckersMP, HaulMP)
  const installedGames = useMemo(() => {
    return systemStatus?.games.filter((g) => g.is_installed) || [];
  }, [systemStatus]);

  const singleplayerGames = useMemo(() => {
    return installedGames.filter((g) => g.id === "ets2" || g.id === "ats");
  }, [installedGames]);

  const multiplayerGames = useMemo(() => {
    return installedGames.filter((g) => g.id === "truckersmp" || g.id === "haulmp");
  }, [installedGames]);

  // FULL-SCREEN MANDATORY LOGIN GATE (blocks Launcher, Play, News, Events & Settings until authenticated)
  if (authChecking) {
    return (
      <div className="h-screen w-screen flex flex-col items-center justify-center bg-[#060a12] text-slate-200 select-none gap-4">
        <img
          src="/nismara-group-logo.svg"
          alt="Nismara Group"
          className="h-12 w-auto object-contain opacity-90 animate-pulse"
        />
        <span className="text-xs text-slate-400 tracking-wide">Memeriksa sesi driver...</span>
      </div>
    );
  }

  if (!hasDriverToken) {
    return (
      <div className="relative h-screen w-screen overflow-hidden bg-[#060a12] text-slate-100 select-none font-sans flex items-center justify-center p-6">
        {/* Toast Notification on Login Gate */}
        {statusToast && (
          <div
            className={`fixed top-5 right-6 z-50 flex items-center gap-2.5 px-4 py-2.5 rounded-lg shadow-2xl border text-sm backdrop-blur-md transition-all ${
              statusToast.isError
                ? "bg-rose-950/90 border-rose-600/60 text-rose-200 shadow-rose-950/50"
                : "bg-slate-900/95 border-sky-500/60 text-sky-200 shadow-sky-950/50"
            }`}
          >
            {statusToast.isError ? (
              <AlertCircle className="w-4 h-4 text-rose-400 shrink-0" />
            ) : (
              <CheckCircle2 className="w-4 h-4 text-sky-400 shrink-0" />
            )}
            <span className="font-medium">{statusToast.message}</span>
          </div>
        )}

        {/* Ambient Background Artwork */}
        <div
          className="absolute inset-0 bg-cover bg-center opacity-20 scale-105 blur-[2px] pointer-events-none"
          style={{ backgroundImage: "url('/images/ets2_truck_images.webp')" }}
        />
        <div className="absolute inset-0 bg-gradient-to-br from-[#050811]/95 via-[#070d1a]/88 to-[#0b1024]/95 pointer-events-none" />
        <div className="absolute -top-32 -left-32 w-96 h-96 rounded-full bg-sky-500/15 blur-3xl pointer-events-none" />
        <div className="absolute -bottom-32 -right-32 w-96 h-96 rounded-full bg-[#5865F2]/20 blur-3xl pointer-events-none" />

        {/* Centered Full-Screen Login Card */}
        <div className="relative z-10 w-full max-w-md rounded-3xl bg-slate-900/80 border border-slate-700/60 shadow-[0_24px_80px_rgba(0,0,0,0.65)] backdrop-blur-xl overflow-hidden">
          {/* Header Banner with Nismara Group Logo */}
          <div className="px-8 pt-9 pb-7 bg-gradient-to-b from-slate-800/60 to-transparent border-b border-slate-800/70 flex flex-col items-center text-center space-y-4">
            <img
              src="/nismara-group-logo.svg"
              alt="Nismara Group"
              className="h-14 w-auto object-contain drop-shadow-[0_4px_20px_rgba(56,189,248,0.2)]"
            />
            <div className="inline-flex items-center gap-2 px-3 py-1 rounded-full bg-sky-500/10 border border-sky-500/25 text-sky-300 text-[11px] font-semibold tracking-wide">
              <span className="w-1.5 h-1.5 rounded-full bg-sky-400" />
              <span>Nismara Companion • v{APP_VERSION}</span>
            </div>
          </div>

          {/* Login Body */}
          <div className="px-8 py-7 space-y-6 text-center">
            <div className="space-y-2">
              <h1 className="text-xl font-extrabold text-white tracking-tight">
                Selamat Datang, Driver
              </h1>
              <p className="text-xs text-slate-400 leading-relaxed">
                Masuk dengan akun Discord Anda untuk membuka game,
                mencatat perjalanan ETS2 &amp; ATS otomatis, dan menampilkan status di Discord.
              </p>
            </div>

            {discordRejected && (
              <div className="p-4 rounded-2xl bg-amber-500/10 border border-amber-500/30 text-left space-y-3">
                <div className="flex items-start gap-2.5 text-amber-200 text-xs leading-relaxed">
                  <AlertCircle className="w-4 h-4 text-amber-400 shrink-0 mt-0.5" />
                  <span>{discordRejected.message}</span>
                </div>
                <button
                  onClick={() =>
                    openUrl(discordRejected.inviteUrl).catch(() =>
                      window.open(discordRejected.inviteUrl, "_blank")
                    )
                  }
                  className="w-full py-2.5 px-4 rounded-xl bg-amber-500 hover:bg-amber-400 text-slate-950 font-bold text-xs flex items-center justify-center gap-2 transition-all cursor-pointer"
                >
                  <span>Gabung Discord Nismara Transport</span>
                  <ExternalLink className="w-3.5 h-3.5" />
                </button>
              </div>
            )}

            <div className="space-y-3">
              {discordLoginPending ? (
                <div className="space-y-2.5">
                  <button
                    disabled
                    className="w-full py-3.5 px-5 rounded-xl bg-[#5865F2]/75 text-white font-bold text-sm flex items-center justify-center gap-2.5 cursor-wait"
                  >
                    <RefreshCw className="w-4 h-4 animate-spin" />
                    <span>Menunggu persetujuan di browser...</span>
                  </button>
                  <button
                    onClick={handleCancelDiscordLogin}
                    className="w-full py-2.5 px-4 rounded-xl bg-slate-800/90 hover:bg-slate-700 text-slate-300 font-semibold text-xs transition-all cursor-pointer"
                  >
                    Batalkan Login
                  </button>
                </div>
              ) : (
                <button
                  onClick={handleStartDiscordLogin}
                  className="w-full py-3.5 px-5 rounded-xl bg-[#5865F2] hover:bg-[#4752C4] active:scale-[0.99] text-white font-bold text-sm flex items-center justify-center gap-2.5 shadow-xl shadow-[#5865F2]/30 transition-all cursor-pointer"
                >
                  <svg className="w-5 h-5 fill-current" viewBox="0 0 24 24" aria-hidden="true">
                    <path d="M20.317 4.37a19.791 19.791 0 0 0-4.885-1.515.074.074 0 0 0-.079.037c-.21.375-.444.864-.608 1.25a18.27 18.27 0 0 0-5.487 0 12.64 12.64 0 0 0-.617-1.25.077.077 0 0 0-.079-.037A19.736 19.736 0 0 0 3.677 4.37a.07.07 0 0 0-.032.027C.533 9.046-.32 13.58.099 18.057a.082.082 0 0 0 .031.057 19.9 19.9 0 0 0 5.993 3.03.078.078 0 0 0 .084-.028c.462-.63.874-1.295 1.226-1.994.021-.041.001-.09-.041-.106a13.107 13.107 0 0 1-1.872-.892.077.077 0 0 1-.008-.128 10.2 10.2 0 0 0 .372-.292.074.074 0 0 1 .077-.01c3.928 1.793 8.18 1.793 12.062 0a.074.074 0 0 1 .078.01c.12.098.246.198.373.292a.077.077 0 0 1-.006.127 12.299 12.299 0 0 1-1.873.892.077.077 0 0 0-.041.107c.36.698.772 1.362 1.225 1.993a.076.076 0 0 0 .084.028 19.839 19.839 0 0 0 6.002-3.03.077.077 0 0 0 .032-.054c.5-5.177-.838-9.674-3.549-13.66a.061.061 0 0 0-.031-.028zM8.02 15.33c-1.183 0-2.157-1.085-2.157-2.419 0-1.333.956-2.419 2.157-2.419 1.21 0 2.176 1.096 2.157 2.42 0 1.333-.956 2.418-2.157 2.418zm7.975 0c-1.183 0-2.157-1.085-2.157-2.419 0-1.333.955-2.419 2.157-2.419 1.21 0 2.176 1.096 2.157 2.42 0 1.333-.946 2.418-2.157 2.418z" />
                  </svg>
                  <span>Masuk dengan Discord</span>
                </button>
              )}
            </div>

            <div className="pt-3 border-t border-slate-800/80 flex items-center justify-between text-[11px] text-slate-500">
              <span>Khusus Driver Nismara VTC</span>
              <button
                onClick={() =>
                  openUrl("https://link.nismara.web.id/discord").catch(() =>
                    window.open("https://link.nismara.web.id/discord", "_blank")
                  )
                }
                className="text-sky-400 hover:text-sky-300 hover:underline font-medium cursor-pointer"
              >
                Daftar di Discord →
              </button>
            </div>
          </div>
        </div>
      </div>
    );
  }

  return (
    <div className="flex h-screen w-screen select-none overflow-hidden bg-[#0a0f18] text-slate-100 font-sans">
      {/* Toast Notification */}
      {statusToast && (
        <div
          className={`fixed top-4 right-6 z-50 flex items-center gap-2.5 px-4 py-2.5 rounded-lg shadow-2xl border text-sm backdrop-blur-md transition-all animate-in fade-in duration-200 ${
            statusToast.isError
              ? "bg-rose-950/90 border-rose-600/60 text-rose-200 shadow-rose-950/50"
              : "bg-slate-900/95 border-sky-500/60 text-sky-200 shadow-sky-950/50"
          }`}
        >
          {statusToast.isError ? (
            <AlertCircle className="w-4 h-4 text-rose-400 shrink-0" />
          ) : (
            <CheckCircle2 className="w-4 h-4 text-sky-400 shrink-0" />
          )}
          <span className="font-medium">{statusToast.message}</span>
        </div>
      )}

      {/* LEFT SIDEBAR NAVIGATION */}
      <aside className="w-20 shrink-0 bg-[#070b12] border-r border-slate-800/80 flex flex-col items-center py-5 justify-between z-20">
        <div className="flex flex-col items-center gap-6 w-full">
          {/* Logo container using nismara_logo.png with version text underneath */}
          <div
            className="flex flex-col items-center group cursor-pointer"
            onClick={() => setShowAboutModal(true)}
            title="Klik untuk info versi Nismara Companion"
          >
            <div className="w-12 h-12 rounded-xl bg-slate-900/90 border border-slate-700/80 flex items-center justify-center p-1.5 shadow-lg shadow-sky-500/10 group-hover:scale-105 group-hover:border-sky-500/50 transition-all">
              <img
                src="/nismara_logo.png"
                alt="Nismara"
                className="w-full h-full object-contain filter drop-shadow"
                onError={(e) => {
                  (e.target as HTMLElement).style.display = "none";
                }}
              />
            </div>
            {/* Version replacing "VTC" text */}
            <span className="text-[10px] font-semibold text-slate-400 group-hover:text-sky-400 mt-1.5 font-mono tracking-tight transition-colors">
              v{APP_VERSION}
            </span>
          </div>

          {/* Navigation Items */}
          <nav className="flex flex-col items-center gap-2.5 w-full px-2">
            {/* Launcher */}
            <button
              onClick={() => setActiveTab("games")}
              className={`flex flex-col items-center justify-center w-full py-2.5 rounded-xl transition-all cursor-pointer ${
                activeTab === "games"
                  ? "bg-sky-500/15 text-sky-400 border border-sky-500/30 shadow-inner shadow-sky-500/10"
                  : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/50"
              }`}
              title="Daftar Game & Launcher"
            >
              <LayoutGrid className="w-5 h-5 mb-1" />
              <span className="text-[11px] font-medium">Launcher</span>
            </button>

            {/* Account (Driver Profile & Ongoing Job) */}
            <button
              onClick={() => setActiveTab("account")}
              className={`flex flex-col items-center justify-center w-full py-2.5 rounded-xl transition-all cursor-pointer relative ${
                activeTab === "account"
                  ? "bg-sky-500/15 text-sky-400 border border-sky-500/30 shadow-inner shadow-sky-500/10"
                  : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/50"
              }`}
              title="Profil Akun & Status Pengiriman"
            >
              <User className="w-5 h-5 mb-1" />
              <span className="text-[11px] font-medium">Account</span>
              {driverProfile?.ongoingJob && (
                <span className="absolute top-2 right-3 w-2 h-2 rounded-full bg-sky-400 animate-ping" />
              )}
            </button>

            {/* News (Newsletter) */}
            <button
              onClick={() => setActiveTab("news")}
              className={`flex flex-col items-center justify-center w-full py-2.5 rounded-xl transition-all cursor-pointer ${
                activeTab === "news"
                  ? "bg-sky-500/15 text-sky-400 border border-sky-500/30 shadow-inner shadow-sky-500/10"
                  : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/50"
              }`}
              title="Newsletter & Kabar Komunitas"
            >
              <Newspaper className="w-5 h-5 mb-1" />
              <span className="text-[11px] font-medium">News</span>
            </button>

            {/* Changelog (MongoDB changelogs: Web Transport, Natasya, Companion) */}
            <button
              onClick={() => setActiveTab("changelog")}
              className={`flex flex-col items-center justify-center w-full py-2.5 rounded-xl transition-all cursor-pointer ${
                activeTab === "changelog"
                  ? "bg-sky-500/15 text-sky-400 border border-sky-500/30 shadow-inner shadow-sky-500/10"
                  : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/50"
              }`}
              title="Catatan Perubahan (Web Transport, Bot Natasya, Nismara Companion)"
            >
              <ScrollText className="w-5 h-5 mb-1" />
              <span className="text-[10px] font-medium">Changelog</span>
            </button>

            {/* Events (with live pulsing badge when active events exist!) */}
            <button
              onClick={() => setActiveTab("events")}
              className={`flex flex-col items-center justify-center w-full py-2.5 rounded-xl transition-all cursor-pointer relative ${
                activeTab === "events"
                  ? "bg-sky-500/15 text-sky-400 border border-sky-500/30 shadow-inner shadow-sky-500/10"
                  : activeEventsCount > 0
                  ? "text-amber-300 bg-amber-500/10 border border-amber-400/35 hover:bg-amber-500/15 shadow-sm shadow-amber-500/15"
                  : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/50"
              }`}
              title={
                activeEventsCount > 0
                  ? `${activeEventsCount} Event Sedang Berlangsung`
                  : "Event & Kontrak Komunitas"
              }
            >
              <Trophy
                className={`w-5 h-5 mb-1 ${
                  activeEventsCount > 0 && activeTab !== "events"
                    ? "text-amber-400 drop-shadow-[0_0_8px_rgba(251,191,36,0.65)]"
                    : ""
                }`}
              />
              <span className="text-[11px] font-medium">Events</span>
              {activeEventsCount > 0 && (
                <span className="absolute -top-1 -right-0.5 flex items-center justify-center">
                  <span className="animate-ping absolute inline-flex h-4 w-4 rounded-full bg-amber-400 opacity-70" />
                  <span className="relative inline-flex items-center justify-center min-w-[18px] h-[18px] px-1 rounded-full bg-gradient-to-br from-amber-400 to-orange-500 text-slate-950 text-[10px] font-black shadow-md shadow-amber-500/40 border border-slate-950">
                    {activeEventsCount > 9 ? "9+" : activeEventsCount}
                  </span>
                </span>
              )}
            </button>

            {/* Settings */}
            <button
              onClick={() => setActiveTab("settings")}
              className={`flex flex-col items-center justify-center w-full py-2.5 rounded-xl transition-all cursor-pointer ${
                activeTab === "settings"
                  ? "bg-sky-500/15 text-sky-400 border border-sky-500/30 shadow-inner shadow-sky-500/10"
                  : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/50"
              }`}
              title="Pengaturan"
            >
              <SettingsIcon className="w-5 h-5 mb-1" />
              <span className="text-[11px] font-medium">Settings</span>
            </button>
          </nav>
        </div>

        {/* Support at bottom */}
        <div className="w-full px-2 flex flex-col items-center">
          <a
            href="https://link.nismara.web.id/discord"
            target="_blank"
            rel="noreferrer"
            className="flex flex-col items-center justify-center w-full py-2 rounded-xl text-slate-400 hover:text-sky-300 hover:bg-slate-800/50 transition-all cursor-pointer"
            title="Nismara Discord & Support"
          >
            <Headphones className="w-5 h-5 mb-1" />
            <span className="text-[10px] font-medium">Support</span>
          </a>
        </div>
      </aside>

      {/* MAIN CONTENT AREA */}
      <div className="flex-1 flex flex-col h-full relative overflow-hidden bg-[#080d16]">
        {/* TOP NEWS TICKER (AS REQUESTED IN WIREFRAMES) */}
        <header className="h-10 shrink-0 bg-[#070b13] border-b border-slate-800/80 px-5 flex items-center justify-between text-xs overflow-hidden z-10">
          <div className="flex items-center gap-3 overflow-hidden">
            <div className="flex items-center gap-1.5 px-2.5 py-0.5 rounded-md bg-amber-500/15 border border-amber-500/30 text-amber-300 font-bold text-[10px] tracking-wider shrink-0 uppercase">
              <Sparkles className="w-3 h-3 text-amber-400" />
              <span>Berita Terbaru</span>
            </div>

            {articles.length > 0 ? (
              <div
                onClick={() => setReadingArticle(articles[tickerIndex % articles.length])}
                className="text-slate-300 hover:text-sky-300 cursor-pointer truncate transition-colors font-medium flex items-center gap-2"
                title="Klik untuk membaca berita ini"
              >
                <span className="truncate">{articles[tickerIndex % articles.length].title}</span>
                <span className="text-[10px] text-slate-500 shrink-0">
                  • {formatNewsDate(articles[tickerIndex % articles.length].publishedAt)}
                </span>
              </div>
            ) : (
              <span className="text-slate-500 italic">Selamat datang di Nismara Companion Hub</span>
            )}
          </div>

          <div className="flex items-center gap-3.5 shrink-0 pl-3">
            {driverProfile?.ongoingJob && (
              <button
                onClick={() => setActiveTab("account")}
                className="flex items-center gap-1.5 px-2.5 py-0.5 rounded-full bg-sky-500/15 border border-sky-500/30 text-sky-300 hover:bg-sky-500/25 text-[11px] font-semibold transition-all cursor-pointer"
                title="Lihat detail pengiriman di menu Akun"
              >
                <span className="w-1.5 h-1.5 rounded-full bg-sky-400 animate-ping" />
                <span>Job #{driverProfile.ongoingJob.jobId}</span>
              </button>
            )}
            <button
              onClick={() => setActiveTab("news")}
              className="text-slate-400 hover:text-white transition-colors cursor-pointer text-[11px] font-medium"
            >
              Semua Berita
            </button>
          </div>
        </header>

        {/* SERVER VERSION ALERT (GATEKEEPER) */}
        {serverVersionAlert && (
          <div className="bg-gradient-to-r from-rose-950 via-rose-900 to-rose-950 border-b border-rose-500/50 px-6 py-2 flex items-center justify-between text-xs text-rose-100 backdrop-blur-md z-40 shadow-lg shadow-rose-950/50">
            <div className="flex items-center gap-2.5">
              <ShieldAlert className="w-4 h-4 text-rose-400 shrink-0 animate-pulse" />
              <span>
                <strong>Versi aplikasi terlalu lama:</strong> Perbarui ke minimal{" "}
                <strong>v{serverVersionAlert.minVersion}</strong> agar bisa terus digunakan.
              </span>
            </div>
            <a
              href={serverVersionAlert.downloadUrl}
              target="_blank"
              rel="noreferrer"
              className="px-3 py-1 rounded-lg bg-rose-600 hover:bg-rose-500 text-white font-bold text-[11px] flex items-center gap-1.5 transition-all shadow-md shrink-0 ml-4 cursor-pointer"
            >
              <span>Unduh v{serverVersionAlert.latestVersion}</span>
              <ExternalLink className="w-3 h-3" />
            </a>
          </div>
        )}

        {/* SYSTEM PREREQUISITES BANNER (VC++ 2015-2022 x64) */}
        {systemPrereqs?.needs_install && (
          <div className="bg-gradient-to-r from-amber-950/95 via-slate-900 to-amber-950/95 border-b border-amber-500/45 px-6 py-2.5 flex items-center justify-between gap-4 text-xs text-amber-100 backdrop-blur-md z-40 shadow-lg shadow-amber-950/40">
            <div className="flex items-center gap-3 min-w-0">
              <div className="w-7 h-7 rounded-lg bg-amber-500/20 border border-amber-400/40 flex items-center justify-center shrink-0 text-amber-300">
                <ShieldAlert className="w-4 h-4" />
              </div>
              <div className="min-w-0">
                <div className="font-bold text-amber-200">
                  Komponen Sistem Windows Perlu Diperbarui
                </div>
                <div className="text-[11px] text-amber-100/80">
                  Pasang Microsoft Visual C++ 2015-2022 agar Companion Phone (F11) dapat dibuka lancar di dalam game.
                </div>
              </div>
            </div>
            <button
              onClick={handleInstallVcRedist}
              disabled={installingPrereqs}
              className="px-3.5 py-1.5 rounded-lg bg-amber-400 hover:bg-amber-300 text-slate-950 font-bold text-[11px] flex items-center gap-1.5 transition-all shadow-md shrink-0 cursor-pointer disabled:opacity-60"
            >
              <Download className={`w-3.5 h-3.5 ${installingPrereqs ? "animate-bounce" : ""}`} />
              <span>{installingPrereqs ? "Memasang..." : "Pasang Sekarang"}</span>
            </button>
          </div>
        )}

        {/* PENDING OFFLINE JOBS SYNC BANNER */}
        {hasDriverToken && pendingOfflineJobs.length > 0 && (
          <div className="bg-gradient-to-r from-amber-950/90 via-slate-900 to-amber-950/90 border-b border-amber-500/40 px-6 py-2.5 flex items-center justify-between gap-4 text-xs text-amber-100 backdrop-blur-md z-40 shadow-lg shadow-amber-950/40">
            <div className="flex items-center gap-3 min-w-0">
              <div className="w-7 h-7 rounded-lg bg-amber-500/20 border border-amber-400/40 flex items-center justify-center shrink-0 text-amber-300">
                <RefreshCw className={`w-3.5 h-3.5 ${syncingOfflineJobs ? "animate-spin" : ""}`} />
              </div>
              <div className="min-w-0">
                <div className="font-bold text-amber-200 flex items-center gap-2">
                  <span>{pendingOfflineJobs.length} Pekerjaan Offline Menunggu Sinkronisasi</span>
                </div>
                <div className="text-[11px] text-amber-200/75 truncate">
                  {pendingOfflineJobs
                    .slice(0, 2)
                    .map(
                      (j) =>
                        `${j.source_city} → ${j.destination_city} (${Math.round(j.distance_km).toLocaleString("id-ID")} km)`
                    )
                    .join(" • ")}
                  {pendingOfflineJobs.length > 2
                    ? ` • +${pendingOfflineJobs.length - 2} lainnya`
                    : ""}
                </div>
              </div>
            </div>
            <button
              onClick={handleSyncPendingOfflineJobs}
              disabled={syncingOfflineJobs}
              className="px-3.5 py-1.5 rounded-lg bg-amber-500 hover:bg-amber-400 disabled:opacity-60 text-slate-950 font-bold text-[11px] flex items-center gap-1.5 transition-all shadow-md shrink-0 cursor-pointer"
            >
              <RefreshCw className={`w-3 h-3 ${syncingOfflineJobs ? "animate-spin" : ""}`} />
              <span>{syncingOfflineJobs ? "Menyinkronkan..." : "Sinkronkan Sekarang"}</span>
            </button>
          </div>
        )}

        {/* TAB 1: LAUNCHER (3-CARD LAYOUT: ETS2 | ATS | UNIFIED MULTIPLAYER STACK) */}
        {activeTab === "games" && (
          <div className="flex-1 w-full h-[calc(100vh-40px)] relative overflow-hidden bg-[#060a12] p-4">
            {installedGames.length === 0 ? (
              <div className="h-full flex flex-col items-center justify-center p-8 text-center space-y-5">
                <div className="w-16 h-16 rounded-2xl bg-slate-900 border border-slate-800 flex items-center justify-center text-sky-400 shadow-lg">
                  <FolderOpen className="w-8 h-8" />
                </div>
                <div className="space-y-2 max-w-md">
                  <h3 className="text-xl font-bold text-white">Game Belum Terdeteksi di PC Ini</h3>
                  <p className="text-xs text-slate-400 leading-relaxed">
                    Nismara Companion belum menemukan folder <strong>ETS2</strong>, <strong>ATS</strong>, <strong>TruckersMP</strong>, atau <strong>HaulMP</strong> di komputer Anda. Atur lokasinya di menu Pengaturan.
                  </p>
                </div>
                <button
                  onClick={() => setActiveTab("settings")}
                  className="px-5 py-2.5 rounded-xl bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold text-xs shadow-lg shadow-sky-500/25 transition-all cursor-pointer flex items-center gap-2"
                >
                  <SettingsIcon className="w-4 h-4" />
                  <span>Buka Pengaturan Game</span>
                </button>
              </div>
            ) : (
              <div className="flex h-full w-full gap-4">
                {singleplayerGames.map((game) => (
                  <div
                    key={game.id}
                    className="flex-1 h-full min-w-0 rounded-2xl border border-white/10 overflow-hidden shadow-2xl shadow-black/50"
                  >
                    {renderGameHeroColumn(game)}
                  </div>
                ))}

                {multiplayerGames.length > 0 && (
                  <div className="flex-1 h-full min-w-0 rounded-2xl border border-white/10 overflow-hidden shadow-2xl shadow-black/50">
                    {renderMultiplayerColumn(multiplayerGames)}
                  </div>
                )}
              </div>
            )}
          </div>
        )}

        {/* TAB 2: ACCOUNT (DRIVER PROFILE & ONGOING JOB MANIFEST) */}
        {activeTab === "account" && (
          <div className="flex-1 w-full overflow-y-auto">
            <div className="p-6 md:p-8 max-w-5xl mx-auto w-full space-y-6">
            {!hasDriverToken ? (
              <div className="p-8 md:p-10 rounded-2xl bg-slate-900/80 border border-slate-800/90 shadow-xl backdrop-blur-md text-center space-y-5 max-w-xl mx-auto mt-8">
                <div className="w-16 h-16 mx-auto rounded-2xl bg-[#5865F2]/15 border border-[#5865F2]/35 flex items-center justify-center text-[#7983F5]">
                  <User className="w-8 h-8" />
                </div>
                <div className="space-y-2">
                  <h2 className="text-2xl font-bold text-white">Masuk sebagai Driver Nismara</h2>
                  <p className="text-sm text-slate-400 leading-relaxed">
                    Hubungkan akun Discord Anda dalam 1 klik untuk menyinkronkan profil, armada, garasi, dan pencatat perjalanan ETS2 / ATS.
                  </p>
                </div>

                {discordRejected && (
                  <div className="p-4 rounded-xl bg-amber-500/10 border border-amber-500/30 text-left space-y-3">
                    <div className="flex items-start gap-2.5 text-amber-200 text-xs leading-relaxed">
                      <AlertCircle className="w-4 h-4 text-amber-400 shrink-0 mt-0.5" />
                      <span>{discordRejected.message}</span>
                    </div>
                    <button
                      onClick={() => openUrl(discordRejected.inviteUrl).catch(() => window.open(discordRejected.inviteUrl, "_blank"))}
                      className="w-full py-2.5 px-4 rounded-xl bg-[#5865F2] hover:bg-[#4752C4] text-white font-bold text-xs flex items-center justify-center gap-2 transition-all cursor-pointer shadow-lg shadow-[#5865F2]/25"
                    >
                      <span>Gabung Server Discord Nismara Transport</span>
                      <ExternalLink className="w-3.5 h-3.5" />
                    </button>
                  </div>
                )}

                <div className="flex items-center justify-center gap-3 pt-1">
                  {discordLoginPending ? (
                    <>
                      <button
                        disabled
                        className="px-6 py-3 rounded-xl bg-[#5865F2]/70 text-white font-bold text-sm flex items-center gap-2.5 cursor-wait"
                      >
                        <RefreshCw className="w-4 h-4 animate-spin" />
                        <span>Menunggu persetujuan di browser...</span>
                      </button>
                      <button
                        onClick={handleCancelDiscordLogin}
                        className="px-4 py-3 rounded-xl bg-slate-800 hover:bg-slate-700 text-slate-300 font-semibold text-xs transition-all cursor-pointer"
                      >
                        Batal
                      </button>
                    </>
                  ) : (
                    <button
                      onClick={handleStartDiscordLogin}
                      className="px-6 py-3 rounded-xl bg-[#5865F2] hover:bg-[#4752C4] text-white font-bold text-sm flex items-center gap-2.5 shadow-xl shadow-[#5865F2]/30 transition-all cursor-pointer"
                    >
                      <ExternalLink className="w-4 h-4" />
                      <span>Masuk dengan Discord</span>
                    </button>
                  )}
                </div>

                <p className="text-[11px] text-slate-500">
                  Belum terdaftar sebagai driver?{" "}
                  <button
                    onClick={() => openUrl("https://link.nismara.web.id/discord").catch(() => window.open("https://link.nismara.web.id/discord", "_blank"))}
                    className="text-sky-400 hover:underline cursor-pointer"
                  >
                    Daftar melalui Discord Nismara Transport
                  </button>
                </p>
              </div>
            ) : (
            <>
            {/* DRIVER PROFILE HEADER */}
            <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800/90 shadow-xl backdrop-blur-md flex flex-col md:flex-row md:items-center justify-between gap-6">
              <div className="flex items-center gap-4">
                <div className="w-16 h-16 rounded-2xl bg-slate-950 border border-sky-500/40 p-1 overflow-hidden shrink-0 shadow-lg shadow-sky-500/10">
                  {driverProfile?.image ? (
                    <img
                      src={driverProfile.image}
                      alt={driverProfile.name}
                      className="w-full h-full object-cover rounded-xl"
                    />
                  ) : (
                    <div className="w-full h-full rounded-xl bg-sky-500/20 flex items-center justify-center text-sky-400 font-bold text-xl">
                      {driverProfile?.name?.slice(0, 2).toUpperCase() || "NS"}
                    </div>
                  )}
                </div>

                <div className="space-y-1">
                  <div className="flex items-center gap-2.5">
                    <h2 className="text-xl font-bold text-white">
                      {driverProfile?.name || "Driver Nismara"}
                    </h2>
                    <span className="px-2.5 py-0.5 rounded-md text-[11px] font-bold bg-sky-500/20 text-sky-300 border border-sky-500/30">
                      {driverProfile?.truckyRank || "Driver"}
                    </span>
                  </div>

                  <div className="flex flex-wrap items-center gap-3 text-xs text-slate-400">
                    {driverProfile?.discordId && (
                      <span>Discord ID: <strong className="font-mono text-slate-300">{driverProfile.discordId}</strong></span>
                    )}
                    {driverProfile?.steamId && (
                      <span>Steam ID: <strong className="font-mono text-slate-300">{driverProfile.steamId}</strong></span>
                    )}
                  </div>
                </div>
              </div>

              {/* STATS PILLS */}
              <div className="grid grid-cols-3 gap-3 text-center shrink-0">
                <div className="p-3 rounded-xl bg-slate-950/70 border border-slate-800">
                  <span className="block text-slate-400 text-[10px] uppercase font-semibold">Saldo NC</span>
                  <span className="font-mono text-sm font-bold text-amber-300">
                    {(driverProfile?.totalNC ?? 0).toLocaleString()}
                  </span>
                </div>
                <div className="p-3 rounded-xl bg-slate-950/70 border border-slate-800">
                  <span className="block text-slate-400 text-[10px] uppercase font-semibold">Level & EXP</span>
                  <span className="font-mono text-sm font-bold text-sky-400">
                    Lv.{driverProfile?.level ?? 1}
                  </span>
                </div>
                <div className="p-3 rounded-xl bg-slate-950/70 border border-slate-800">
                  <span className="block text-slate-400 text-[10px] uppercase font-semibold">Poin Penalti</span>
                  <span className="font-mono text-sm font-bold text-emerald-400">
                    {driverProfile?.penaltyPoints ?? 0}
                  </span>
                </div>
              </div>
            </div>

            {/* ONGOING JOB MANIFEST / LAST JOB RECEIPT */}
            <div className="space-y-3">
              <h3 className="text-sm font-bold text-slate-200 uppercase tracking-wider flex items-center gap-2">
                <PackageCheck className="w-4 h-4 text-sky-400" />
                <span>Status Pengiriman & Operasional</span>
              </h3>

              {driverProfile?.ongoingJob ? (
                <div className="rounded-2xl bg-gradient-to-br from-slate-900/90 via-[#0c1626] to-slate-900/90 border border-sky-500/40 p-6 shadow-xl backdrop-blur-md relative overflow-hidden">
                  <div className="flex items-center justify-between pb-4 border-b border-slate-800/80 mb-5">
                    <div className="flex items-center gap-2.5">
                      <span className="w-2.5 h-2.5 rounded-full bg-sky-400 animate-ping" />
                      <span className="text-xs font-bold text-sky-400 uppercase tracking-widest">
                        PENGIRIMAN AKTIF
                      </span>
                    </div>
                    <div className="flex items-center gap-2">
                      {driverProfile.ongoingJob.jobCategory === "coach" && (
                        <span className="text-[10px] font-bold px-2 py-0.5 rounded bg-emerald-500/20 border border-emerald-500/30 text-emerald-300">
                          COACH
                        </span>
                      )}
                      {driverProfile.ongoingJob.tracker && (
                        <span className="text-[10px] font-bold px-2 py-0.5 rounded bg-amber-500/15 border border-amber-500/30 text-amber-300">
                          {driverProfile.ongoingJob.tracker}
                        </span>
                      )}
                      <span className="text-xs font-mono px-2.5 py-1 rounded-md bg-sky-500/15 border border-sky-500/30 text-sky-300">
                        Job #{driverProfile.ongoingJob.jobId}
                      </span>
                    </div>
                  </div>

                  <div className="grid grid-cols-1 md:grid-cols-3 gap-6 items-center">
                    <div className="md:col-span-2 space-y-3">
                      <div className="flex items-center gap-3 text-lg font-bold text-white">
                        <span className="px-3.5 py-1.5 rounded-xl bg-slate-800 border border-slate-700">
                          {driverProfile.ongoingJob.sourceCity}
                        </span>
                        <ArrowRight className="w-5 h-5 text-sky-400 shrink-0" />
                        <span className="px-3.5 py-1.5 rounded-xl bg-slate-800 border border-slate-700">
                          {driverProfile.ongoingJob.destinationCity}
                        </span>
                      </div>

                      <div className="flex flex-wrap items-center gap-4 text-xs text-slate-300">
                        <span className="flex items-center gap-1.5">
                          <Truck className="w-4 h-4 text-slate-400" />
                          {driverProfile.ongoingJob.jobCategory === "coach" ? (
                            <>
                              <strong>Penumpang:</strong> {driverProfile.ongoingJob.totalPassengers ?? 0} Pax
                              {driverProfile.ongoingJob.stops?.length ? (
                                <span className="text-sky-300 ml-1">
                                  ({driverProfile.ongoingJob.stops.length} Halte)
                                </span>
                              ) : null}
                            </>
                          ) : (
                            <>
                              <strong>Muatan:</strong> {driverProfile.ongoingJob.cargoName}
                            </>
                          )}
                        </span>
                        {driverProfile.ongoingJob.lockedCargoPrice &&
                          driverProfile.ongoingJob.lockedCargoPrice > 0 && (
                            <span className="px-2 py-0.5 rounded bg-amber-500/15 text-amber-300 border border-amber-500/30 text-[10px] font-mono font-bold">
                              {driverProfile.ongoingJob.lockedCargoPrice.toFixed(2)} NC/km
                            </span>
                          )}
                        {driverProfile.ongoingJob.isSpecialContract && (
                          <span className="px-2 py-0.5 rounded bg-amber-500/20 text-amber-300 border border-amber-500/30 text-[10px] font-bold">
                            SPECIAL CONTRACT
                          </span>
                        )}
                      </div>

                      {(() => {
                        const drivenKm = Math.round(
                          driverProfile.ongoingJob.checkpoint?.drivenDistanceKm ?? 0
                        );
                        const plannedKm = Math.round(
                          driverProfile.ongoingJob.plannedDistanceKm ?? 0
                        );
                        if (plannedKm <= 0) return null;
                        const pct = Math.min(100, Math.max(0, Math.round((drivenKm / plannedKm) * 100)));
                        return (
                          <div className="space-y-1.5 pt-1 max-w-md">
                            <div className="flex justify-between text-[11px] text-slate-400">
                              <span>Progres Perjalanan</span>
                              <span className="font-mono text-sky-300 font-semibold">{pct}%</span>
                            </div>
                            <div className="w-full h-1.5 rounded-full bg-slate-800 overflow-hidden">
                              <div
                                style={{ width: `${pct}%` }}
                                className="h-full rounded-full bg-gradient-to-r from-sky-500 to-emerald-400 transition-all"
                              />
                            </div>
                          </div>
                        );
                      })()}
                    </div>

                    {(() => {
                      const cp = driverProfile.ongoingJob.checkpoint;
                      const drivenKm = Math.round(cp?.drivenDistanceKm ?? 0);
                      const plannedKm = Math.round(
                        driverProfile.ongoingJob.plannedDistanceKm ?? 0
                      );
                      const fuelL = Math.round(cp?.fuelUsedLiters ?? 0);
                      const maxDmgPct = Math.round(
                        Math.max(
                          cp?.accumVehicleDamage ?? 0,
                          cp?.accumTrailerDamage ?? 0,
                          cp?.accumCargoDamage ?? 0
                        ) * 100
                      );
                      const dmgColor =
                        maxDmgPct <= 1
                          ? "text-emerald-400"
                          : maxDmgPct <= 10
                          ? "text-amber-400"
                          : "text-rose-400";
                      const isCoach = driverProfile.ongoingJob.jobCategory === "coach";
                      const satPct = Math.round(cp?.passengerSatisfaction ?? 100);
                      const satColor =
                        satPct >= 80
                          ? "text-emerald-400"
                          : satPct >= 60
                          ? "text-amber-400"
                          : "text-rose-400";

                      return (
                        <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 text-xs space-y-2">
                          <div className="flex justify-between text-slate-400">
                            <span>Jarak Tempuh:</span>
                            <span className="font-mono text-white font-bold">
                              {plannedKm > 0 ? `${drivenKm} / ${plannedKm} km` : `${drivenKm} km`}
                            </span>
                          </div>
                          <div className="flex justify-between text-slate-400">
                            <span>Bahan Bakar:</span>
                            <span className="font-mono text-white font-bold">{fuelL} L</span>
                          </div>
                          {isCoach && (
                            <div className="flex justify-between text-slate-400">
                              <span>Kepuasan Penumpang:</span>
                              <span className={`font-mono font-bold ${satColor}`}>{satPct}%</span>
                            </div>
                          )}
                          <div className="flex justify-between text-slate-400">
                            <span>Kerusakan:</span>
                            <span className={`font-mono font-bold ${dmgColor}`}>{maxDmgPct}%</span>
                          </div>
                        </div>
                      );
                    })()}
                  </div>
                </div>
              ) : driverProfile?.lastCompletedJob ? (
                <div className="rounded-2xl bg-slate-900/80 border border-emerald-500/30 p-6 shadow-xl backdrop-blur-md">
                  <div className="flex items-center justify-between pb-4 border-b border-slate-800/80 mb-4">
                    <div className="flex items-center gap-2">
                      <CheckCircle2 className="w-4 h-4 text-emerald-400" />
                      <span className="text-xs font-bold text-emerald-400 uppercase tracking-widest">
                        Pengiriman Terakhir
                      </span>
                    </div>
                    {driverProfile.lastCompletedJob.deliveredAt && (
                      <span className="text-xs text-slate-400">
                        {formatNewsDate(driverProfile.lastCompletedJob.deliveredAt)}
                      </span>
                    )}
                  </div>

                  <div className="flex flex-wrap items-center justify-between gap-4">
                    <div className="space-y-1">
                      <div className="flex items-center gap-2.5 text-base font-bold text-white">
                        <span>{driverProfile.lastCompletedJob.sourceCity}</span>
                        <ArrowRight className="w-4 h-4 text-emerald-400" />
                        <span>{driverProfile.lastCompletedJob.destinationCity}</span>
                      </div>
                      <div className="text-xs text-slate-400 flex flex-wrap items-center gap-2">
                        {driverProfile.lastCompletedJob.jobCategory === "coach" ? (
                          <span>
                            Coach: <strong className="text-slate-200">{driverProfile.lastCompletedJob.totalPassengers ?? 0} Pax</strong>
                            {typeof driverProfile.lastCompletedJob.passengerSatisfaction === "number" && (
                              <span> • Kepuasan {driverProfile.lastCompletedJob.passengerSatisfaction.toFixed(1)}%</span>
                            )}
                            {" • "}{driverProfile.lastCompletedJob.distanceKm} km
                          </span>
                        ) : (
                          <span>
                            Muatan: <strong className="text-slate-200">{driverProfile.lastCompletedJob.cargoName}</strong> • {driverProfile.lastCompletedJob.distanceKm} km
                          </span>
                        )}
                        {driverProfile.lastCompletedJob.tracker && (
                          <span className="px-1.5 py-0.5 rounded bg-amber-500/15 border border-amber-500/30 text-amber-300 text-[10px] font-bold">
                            {driverProfile.lastCompletedJob.tracker}
                          </span>
                        )}
                      </div>
                    </div>

                    <div className="flex items-center gap-3">
                      <div className="px-3.5 py-1.5 rounded-xl bg-emerald-500/15 border border-emerald-500/30 text-emerald-300 font-bold text-xs flex items-center gap-1.5">
                        <Coins className="w-3.5 h-3.5 text-emerald-400" />
                        <span>+{driverProfile.lastCompletedJob.revenue.toLocaleString()} NC</span>
                      </div>
                      {driverProfile.lastCompletedJob.xp && (
                        <div className="px-3.5 py-1.5 rounded-xl bg-sky-500/15 border border-sky-500/30 text-sky-300 font-bold text-xs">
                          +{driverProfile.lastCompletedJob.xp} XP
                        </div>
                      )}
                    </div>
                  </div>
                </div>
              ) : (
                <div className="p-6 rounded-2xl bg-slate-900/60 border border-slate-800 text-center text-xs text-slate-400">
                  Belum ada pengiriman aktif. Ambil pekerjaan di ETS2 atau ATS agar perjalanan tercatat otomatis.
                </div>
              )}
            </div>

            {/* GARAGE & FLEET SUMMARY */}
            {driverProfile?.garage && (
              <div className="space-y-3">
                <h3 className="text-sm font-bold text-slate-200 uppercase tracking-wider flex items-center gap-2">
                  <Warehouse className="w-4 h-4 text-amber-400" />
                  <span>Garasi & Fasilitas Perusahaan</span>
                </h3>

                <div className="grid grid-cols-2 sm:grid-cols-4 gap-3 text-center">
                  <div className="p-4 rounded-xl bg-slate-900/80 border border-slate-800">
                    <div className="flex items-center justify-center gap-1.5 text-slate-400 text-xs mb-1">
                      <Truck className="w-3.5 h-3.5" />
                      <span>Kapasitas Slot</span>
                    </div>
                    <span className="font-mono text-base font-bold text-white">
                      {driverProfile.garage.fleetSlotUsed ?? 0} / {driverProfile.garage.fleetSlot ?? 0}
                    </span>
                  </div>

                  <div className="p-4 rounded-xl bg-slate-900/80 border border-slate-800">
                    <div className="flex items-center justify-center gap-1.5 text-slate-400 text-xs mb-1">
                      <Fuel className="w-3.5 h-3.5" />
                      <span>Stok Solar</span>
                    </div>
                    <span className="font-mono text-base font-bold text-white">
                      {(driverProfile.garage.fuelStock ?? 0).toLocaleString()} L
                    </span>
                  </div>

                  <div className="p-4 rounded-xl bg-slate-900/80 border border-slate-800">
                    <div className="flex items-center justify-center gap-1.5 text-slate-400 text-xs mb-1">
                      <Ticket className="w-3.5 h-3.5" />
                      <span>Brankas Tiket</span>
                    </div>
                    <span className="font-mono text-base font-bold text-white">
                      {(driverProfile.garage.safeboxStock ?? 0).toLocaleString()} Tiket
                    </span>
                  </div>

                  <div className="p-4 rounded-xl bg-slate-900/80 border border-slate-800">
                    <div className="flex items-center justify-center gap-1.5 text-slate-400 text-xs mb-1">
                      <Coins className="w-3.5 h-3.5" />
                      <span>Level Fasilitas</span>
                    </div>
                    <span className="font-mono text-base font-bold text-emerald-400">
                      Lv.{driverProfile.garage.safeboxLevel ?? 1}
                    </span>
                  </div>
                </div>
              </div>
            )}

            {/* FLEET ROSTER */}
            {driverProfile?.fleets && driverProfile.fleets.length > 0 && (
              <div className="space-y-3">
                <h3 className="text-sm font-bold text-slate-200 uppercase tracking-wider flex items-center gap-2">
                  <Truck className="w-4 h-4 text-sky-400" />
                  <span>Daftar Armada Truk ({driverProfile.fleets.length} Unit)</span>
                </h3>

                <div className="grid grid-cols-1 sm:grid-cols-2 md:grid-cols-3 gap-4">
                  {driverProfile.fleets.map((fleet) => (
                    <div
                      key={fleet.id}
                      className="p-4 rounded-xl bg-slate-900/70 border border-slate-800 flex flex-col justify-between gap-3"
                    >
                      <div className="space-y-2">
                        <div className="flex items-center justify-between">
                          <span className="px-2 py-0.5 rounded text-[10px] font-mono font-bold bg-sky-500/15 text-sky-300 border border-sky-500/30">
                            {fleet.fleetNumber}
                          </span>
                          <span className="text-[11px] text-slate-400 font-mono">
                            {Math.round(fleet.odometer).toLocaleString()} km
                          </span>
                        </div>
                        <h4 className="text-sm font-bold text-white">{fleet.fleetName}</h4>
                      </div>

                      {fleet.photoUrl && (
                        <div className="w-full h-24 rounded-lg bg-slate-950 overflow-hidden">
                          <img
                            src={fleet.photoUrl}
                            alt={fleet.fleetName}
                            className="w-full h-full object-cover"
                          />
                        </div>
                      )}
                    </div>
                  ))}
                </div>
              </div>
            )}
            </>
            )}
            </div>
          </div>
        )}

        {/* TAB 3: NEWS (SANITY CMS: CARDS, IMAGES & ARTICLE READER MODAL) */}
        {activeTab === "news" && (
          <div className="flex-1 w-full overflow-y-auto">
            <div className="p-6 md:p-8 max-w-5xl mx-auto w-full">
            <div className="mb-6 flex flex-col md:flex-row md:items-center justify-between gap-4">
              <div>
                <h2 className="text-2xl font-bold text-white flex items-center gap-2">
                  <Newspaper className="w-6 h-6 text-sky-400" />
                  <span>Kabar & Pengumuman Nismara</span>
                </h2>
                <p className="text-sm text-slate-400 mt-1">
                  Berita resmi, catatan update, dan pengumuman komunitas Nismara Group.
                </p>
              </div>

              <button
                onClick={() => fetchSanityArticles(true)}
                disabled={newsLoading}
                className="self-start md:self-auto px-4 py-2 rounded-xl bg-slate-800/80 hover:bg-slate-700 border border-slate-700/80 text-slate-200 text-xs font-semibold flex items-center gap-2 transition-all cursor-pointer disabled:opacity-50"
              >
                <RefreshCw className={`w-3.5 h-3.5 ${newsLoading ? "animate-spin text-sky-400" : ""}`} />
                <span>{newsLoading ? "Memuat..." : "Segarkan Berita"}</span>
              </button>
            </div>

            {/* Category Filter Pills */}
            <div className="flex items-center gap-2 overflow-x-auto pb-3 mb-6 scrollbar-none">
              {availableCategories.map((cat) => (
                <button
                  key={cat}
                  onClick={() => setSelectedCategory(cat)}
                  className={`px-3.5 py-1.5 rounded-full text-xs font-semibold transition-all cursor-pointer whitespace-nowrap ${
                    selectedCategory === cat
                      ? "bg-sky-500 text-white shadow-md shadow-sky-500/20"
                      : "bg-slate-800/60 hover:bg-slate-800 text-slate-400 hover:text-slate-200 border border-slate-700/50"
                  }`}
                >
                  {cat === "ALL" ? "Semua Kategori" : cat}
                </button>
              ))}
            </div>

            {/* Error banner if any */}
            {newsError && (
              <div className="p-4 rounded-xl bg-rose-500/10 border border-rose-500/30 text-rose-300 text-xs flex items-center justify-between mb-6">
                <div className="flex items-center gap-2">
                  <AlertCircle className="w-4 h-4 shrink-0 text-rose-400" />
                  <span>{newsError}</span>
                </div>
                <button
                  onClick={() => fetchSanityArticles(true)}
                  className="px-3 py-1 bg-rose-500/20 hover:bg-rose-500/30 text-rose-200 font-bold rounded-lg cursor-pointer transition-all"
                >
                  Coba Lagi
                </button>
              </div>
            )}

            {/* Articles Grid */}
            {newsLoading && articles.length === 0 ? (
              <div className="grid grid-cols-1 md:grid-cols-2 gap-5">
                {[1, 2, 3, 4].map((i) => (
                  <div key={i} className="p-5 rounded-2xl bg-slate-900/60 border border-slate-800 animate-pulse flex flex-col gap-3">
                    <div className="w-full h-44 rounded-xl bg-slate-800/70" />
                    <div className="h-4 w-28 rounded bg-slate-800" />
                    <div className="h-6 w-3/4 rounded bg-slate-800" />
                    <div className="h-12 w-full rounded bg-slate-800/50" />
                  </div>
                ))}
              </div>
            ) : filteredArticles.length === 0 ? (
              <div className="p-12 text-center rounded-2xl bg-slate-900/40 border border-slate-800 text-slate-400">
                <Newspaper className="w-10 h-10 mx-auto mb-3 opacity-40 text-slate-500" />
                <p className="text-sm">Tidak ada artikel untuk kategori ini.</p>
              </div>
            ) : (
              <div className="grid grid-cols-1 md:grid-cols-2 gap-5">
                {filteredArticles.map((article) => {
                  const imgUrl = getSanityImageUrl(article.mainImage?.asset?._ref);
                  const excerpt =
                    article.seoDescription ||
                    extractBlockText(article.body).slice(0, 160) + "...";

                  return (
                    <article
                      key={article._id}
                      className="group rounded-2xl bg-slate-900/70 border border-slate-800/90 hover:border-slate-700/80 hover:bg-slate-900/90 transition-all flex flex-col overflow-hidden backdrop-blur-sm shadow-lg shadow-black/20"
                    >
                      {imgUrl ? (
                        <div className="relative w-full h-48 bg-slate-950 overflow-hidden">
                          <img
                            src={imgUrl}
                            alt={article.title}
                            className="w-full h-full object-cover group-hover:scale-105 transition-transform duration-300"
                            loading="lazy"
                          />
                          <div className="absolute inset-0 bg-gradient-to-t from-slate-900 via-transparent to-black/20" />
                          <div className="absolute top-3 left-3 flex flex-wrap gap-1.5">
                            {article.categories?.map((cat, idx) => (
                              <span
                                key={idx}
                                className={`px-2.5 py-0.5 rounded-md text-[10px] font-bold uppercase tracking-wider border backdrop-blur-md ${getCategoryColor(
                                  cat.title,
                                )}`}
                              >
                                {cat.title}
                              </span>
                            ))}
                          </div>
                        </div>
                      ) : (
                        <div className="p-4 pb-0 flex items-center gap-1.5">
                          {article.categories?.map((cat, idx) => (
                            <span
                              key={idx}
                              className={`px-2.5 py-0.5 rounded-md text-[10px] font-bold uppercase tracking-wider border ${getCategoryColor(
                                cat.title,
                              )}`}
                            >
                              {cat.title}
                            </span>
                          ))}
                        </div>
                      )}

                      <div className="p-5 flex-1 flex flex-col justify-between gap-4">
                        <div className="space-y-2">
                          <div className="flex items-center justify-between text-[11px] text-slate-400">
                            <span className="flex items-center gap-1">
                              <Calendar className="w-3.5 h-3.5 text-slate-500" />
                              <span>{formatNewsDate(article.publishedAt)}</span>
                            </span>
                          </div>

                          <h3 className="text-base font-bold text-white group-hover:text-sky-300 transition-colors line-clamp-2">
                            {article.title}
                          </h3>

                          <p className="text-xs text-slate-300/90 leading-relaxed line-clamp-3">
                            {excerpt}
                          </p>
                        </div>

                        <div className="pt-3 border-t border-slate-800/80 flex items-center justify-between gap-2">
                          <button
                            onClick={() => setReadingArticle(article)}
                            className="px-3 py-1.5 rounded-lg bg-sky-500/15 hover:bg-sky-500/25 border border-sky-500/30 text-sky-300 text-xs font-semibold flex items-center gap-1.5 transition-all cursor-pointer"
                          >
                            <BookOpen className="w-3.5 h-3.5" />
                            <span>Baca Selengkapnya</span>
                          </button>

                          {article.slug?.current && (
                            <button
                              onClick={() => {
                                const url = `https://transport.nismara.web.id/articles/${article.slug?.current}`;
                                openUrl(url).catch(() => window.open(url, "_blank"));
                              }}
                              className="text-slate-400 hover:text-white p-1.5 rounded-lg hover:bg-slate-800 transition-colors cursor-pointer"
                              title="Buka di Browser"
                            >
                              <ExternalLink className="w-4 h-4" />
                            </button>
                          )}
                        </div>
                      </div>
                    </article>
                  );
                })}
              </div>
            )}
            </div>
          </div>
        )}

        {/* TAB 3B: CHANGELOG (MONGODB `changelogs` — WEB TRANSPORT, NATASYA, COMPANION) */}
        {activeTab === "changelog" && (
          <ChangelogView
            entriesByProduct={changelogByProduct}
            loading={loadingChangelog}
            onRefresh={() => fetchChangelog(true)}
          />
        )}

        {/* TAB 4: EVENTS (CONTRACTS, COUPONS, GIVEAWAYS, QUESTS & DETAIL MODAL) */}
        {activeTab === "events" && (
          <div className="flex-1 w-full overflow-y-auto">
            <div className="p-6 md:p-8 max-w-5xl mx-auto w-full">
            <div className="mb-6 flex flex-col md:flex-row md:items-center justify-between gap-4">
              <div>
                <h2 className="text-2xl font-bold text-white flex items-center gap-2">
                  <Trophy className="w-6 h-6 text-amber-400" />
                  <span>Event, Kontrak & Quest VTC</span>
                </h2>
                <p className="text-sm text-slate-400 mt-1">
                  Kontrak khusus, giveaway, kupon hadiah, dan event bonus NC resmi Nismara.
                </p>
              </div>

              <button
                onClick={fetchTrackerEvents}
                disabled={eventsLoading}
                className="self-start md:self-auto px-4 py-2 rounded-xl bg-slate-800/80 hover:bg-slate-700 border border-slate-700/80 text-slate-200 text-xs font-semibold flex items-center gap-2 transition-all cursor-pointer disabled:opacity-50"
              >
                <RefreshCw className={`w-3.5 h-3.5 ${eventsLoading ? "animate-spin text-amber-400" : ""}`} />
                <span>{eventsLoading ? "Memuat..." : "Segarkan Event"}</span>
              </button>
            </div>

            {/* Filter Tabs */}
            <div className="flex items-center gap-2 overflow-x-auto pb-3 mb-6 scrollbar-none">
              {[
                { key: "ALL", label: "Semua Event" },
                { key: "CONTRACT", label: "Special Contracts" },
                { key: "COUPON", label: "Kupon Hadiah" },
                { key: "GIVEAWAY", label: "Giveaways" },
                { key: "NC_EVENT", label: "Bonus Multiplier" },
              ].map((tab) => (
                <button
                  key={tab.key}
                  onClick={() => setSelectedEventType(tab.key)}
                  className={`px-3.5 py-1.5 rounded-full text-xs font-semibold transition-all cursor-pointer whitespace-nowrap ${
                    selectedEventType === tab.key
                      ? "bg-amber-500 text-slate-950 font-bold shadow-md shadow-amber-500/20"
                      : "bg-slate-800/60 hover:bg-slate-800 text-slate-400 hover:text-slate-200 border border-slate-700/50"
                  }`}
                >
                  {tab.label}
                </button>
              ))}
            </div>

            {/* Error banner */}
            {eventsError && (
              <div className="p-4 rounded-xl bg-rose-500/10 border border-rose-500/30 text-rose-300 text-xs flex items-center justify-between mb-6">
                <div className="flex items-center gap-2">
                  <AlertCircle className="w-4 h-4 shrink-0 text-rose-400" />
                  <span>{eventsError}</span>
                </div>
                <button
                  onClick={fetchTrackerEvents}
                  className="px-3 py-1 bg-rose-500/20 hover:bg-rose-500/30 text-rose-200 font-bold rounded-lg cursor-pointer transition-all"
                >
                  Coba Lagi
                </button>
              </div>
            )}

            {/* Events Grid */}
            {eventsLoading && eventsFeed.length === 0 ? (
              <div className="grid grid-cols-1 md:grid-cols-2 gap-5">
                {[1, 2, 3, 4].map((i) => (
                  <div key={i} className="p-5 rounded-2xl bg-slate-900/60 border border-slate-800 animate-pulse flex flex-col gap-3">
                    <div className="w-full h-40 rounded-xl bg-slate-800/70" />
                    <div className="h-4 w-28 rounded bg-slate-800" />
                    <div className="h-6 w-3/4 rounded bg-slate-800" />
                    <div className="h-10 w-full rounded bg-slate-800/50" />
                  </div>
                ))}
              </div>
            ) : filteredEvents.length === 0 ? (
              <div className="p-12 text-center rounded-2xl bg-slate-900/40 border border-slate-800 text-slate-400">
                <Trophy className="w-10 h-10 mx-auto mb-3 opacity-40 text-slate-500" />
                <p className="text-sm">Tidak ada event dalam kategori ini.</p>
              </div>
            ) : (
              <div className="grid grid-cols-1 md:grid-cols-2 gap-5">
                {filteredEvents.map((item) => (
                  <div
                    key={item.id}
                    className="group rounded-2xl bg-slate-900/70 border border-slate-800/90 hover:border-slate-700/80 hover:bg-slate-900/90 transition-all flex flex-col overflow-hidden backdrop-blur-sm shadow-lg shadow-black/20"
                  >
                    {item.imageUrl ? (
                      <div className="relative w-full h-44 bg-slate-950 overflow-hidden">
                        <img
                          src={item.imageUrl}
                          alt={item.title}
                          className="w-full h-full object-cover group-hover:scale-105 transition-transform duration-300"
                          loading="lazy"
                        />
                        <div className="absolute inset-0 bg-gradient-to-t from-slate-900 via-transparent to-black/20" />
                        <div className="absolute top-3 left-3 flex items-center gap-1.5">
                          <span className={`px-2.5 py-0.5 rounded-md text-[10px] font-bold uppercase tracking-wider border backdrop-blur-md ${item.badgeColor}`}>
                            {item.typeLabel}
                          </span>
                          {item.isActive ? (
                            <span className="px-2 py-0.5 rounded-md text-[10px] font-bold bg-emerald-500/80 text-white backdrop-blur-md flex items-center gap-1 shadow-sm">
                              <span className="w-1.5 h-1.5 rounded-full bg-white animate-pulse" />
                              AKTIF
                            </span>
                          ) : item.isScheduled ? (
                            <span className="px-2 py-0.5 rounded-md text-[10px] font-bold bg-sky-500/80 text-white backdrop-blur-md">
                              TERJADWAL
                            </span>
                          ) : (
                            <span className="px-2 py-0.5 rounded-md text-[10px] font-bold bg-slate-700/80 text-slate-300 backdrop-blur-md">
                              SELESAI
                            </span>
                          )}
                        </div>
                      </div>
                    ) : (
                      <div className="p-5 pb-0 flex items-center justify-between">
                        <span className={`px-2.5 py-0.5 rounded-md text-[10px] font-bold uppercase tracking-wider border ${item.badgeColor}`}>
                          {item.typeLabel}
                        </span>
                      </div>
                    )}

                    <div className="p-5 flex-1 flex flex-col justify-between gap-4">
                      <div className="space-y-2.5">
                        <div className="flex items-center gap-1 text-[11px] text-slate-400">
                          <Calendar className="w-3.5 h-3.5 text-slate-500" />
                          <span>
                            {formatNewsDate(item.startDate || "")}
                            {item.endDate ? ` - ${formatNewsDate(item.endDate)}` : ""}
                          </span>
                        </div>

                        <h3 className="text-base font-bold text-white group-hover:text-amber-300 transition-colors">
                          {item.title}
                        </h3>

                        {item.description && (
                          <p className="text-xs text-slate-300/90 leading-relaxed line-clamp-2">
                            {item.description}
                          </p>
                        )}

                        {item.type === "COUPON" && item.couponCode && (
                          <div className="p-2.5 rounded-xl bg-amber-500/10 border border-amber-500/30 flex items-center justify-between">
                            <div className="text-xs">
                              <span className="text-slate-400 block text-[10px]">KODE KUPON:</span>
                              <span className="font-mono font-bold text-amber-300 text-sm">
                                {item.couponCode}
                              </span>
                            </div>
                            <button
                              onClick={() => handleCopyCouponCode(item.couponCode || "")}
                              className="px-2.5 py-1 rounded-lg bg-amber-500 hover:bg-amber-400 text-slate-950 font-bold text-xs flex items-center gap-1 transition-all cursor-pointer"
                            >
                              {copiedCouponCode === item.couponCode ? (
                                <>
                                  <Check className="w-3.5 h-3.5" />
                                  <span>Tersalin</span>
                                </>
                              ) : (
                                <>
                                  <Copy className="w-3.5 h-3.5" />
                                  <span>Salin</span>
                                </>
                              )}
                            </button>
                          </div>
                        )}
                      </div>

                      <div className="pt-3 border-t border-slate-800/80 flex items-center justify-between">
                        <button
                          onClick={() => setSelectedEventDetail(item)}
                          className="px-3.5 py-1.5 rounded-lg bg-amber-500/15 hover:bg-amber-500/25 border border-amber-500/30 text-amber-300 text-xs font-semibold flex items-center gap-1.5 transition-all cursor-pointer"
                        >
                          <Trophy className="w-3.5 h-3.5" />
                          <span>Lihat Rincian Event</span>
                        </button>

                        {item.type === "GIVEAWAY" && item.prizes && (
                          <span className="text-[11px] text-slate-400 flex items-center gap-1">
                            <Gift className="w-3.5 h-3.5 text-amber-400" />
                            <span>{item.prizes.length} Tingkat Hadiah</span>
                          </span>
                        )}
                      </div>
                    </div>
                  </div>
                ))}
              </div>
            )}
            </div>
          </div>
        )}

        {/* TAB 5: SETTINGS */}
        {activeTab === "settings" && (
          <div className="flex-1 w-full overflow-y-auto">
            <div className="p-6 md:p-8 max-w-4xl mx-auto w-full space-y-6">
            <div>
              <h2 className="text-2xl font-bold text-white flex items-center gap-2">
                <SettingsIcon className="w-6 h-6 text-sky-400" />
                <span>Pengaturan Nismara Companion</span>
              </h2>
              <p className="text-sm text-slate-400 mt-1">
                Atur lokasi game, akun Discord, Companion Phone, dan Cabin HUD.
              </p>

              {/* Settings Sub-Navigation */}
              <div className="mt-4 inline-flex flex-wrap items-center gap-1.5 p-1 rounded-xl bg-slate-900 border border-slate-800">
                {[
                  { id: "general", label: "Umum & Game" },
                  { id: "hud", label: "Cabin HUD" },
                  { id: "phone", label: "Companion Phone" },
                ].map((sub) => (
                  <button
                    key={sub.id}
                    type="button"
                    onClick={() => setSettingsSubTab(sub.id as "general" | "hud" | "phone")}
                    className={`px-3.5 py-1.5 rounded-lg text-xs font-bold transition-all cursor-pointer ${
                      settingsSubTab === sub.id
                        ? "bg-sky-500 text-slate-950 shadow-sm"
                        : "text-slate-400 hover:text-slate-200 hover:bg-slate-800/70"
                    }`}
                  >
                    {sub.label}
                  </button>
                ))}
              </div>
            </div>

            {settingsSubTab === "hud" && <CabinHudSettingsSection onNotify={notify} />}

            {settingsSubTab === "phone" && <PhoneCustomizationSection onNotify={notify} />}

            {settingsSubTab === "general" && (
            <>
            {/* GAME SETTINGS (TRUCKY-STYLE INSTALL DIR & HOME / DOCUMENTS DIR) */}
            {(() => {
              const ets2Detected = systemStatus?.games.find((g) => g.id === "ets2");
              const atsDetected = systemStatus?.games.find((g) => g.id === "ats");
              const tmpDetected = systemStatus?.games.find((g) => g.id === "truckersmp");
              const haulDetected = systemStatus?.games.find((g) => g.id === "haulmp");

              const ets2InstallDisplay = customEts2Path || (ets2Detected?.is_installed ? ets2Detected.game_path : "");
              const atsInstallDisplay = customAtsPath || (atsDetected?.is_installed ? atsDetected.game_path : "");
              const ets2HomeDisplay = customEts2HomeDir || detectedHomeInfo?.ets2_effective_home || "";
              const atsHomeDisplay = customAtsHomeDir || detectedHomeInfo?.ats_effective_home || "";
              const tmpDisplay = customTruckersMpPath || (tmpDetected?.is_installed ? tmpDetected.exe_path : "");
              const haulDisplay = customHaulMpPath || (haulDetected?.is_installed ? haulDetected.exe_path : "");

              return (
                <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-6">
                  <div className="flex flex-wrap items-center justify-between gap-3">
                    <div>
                      <div className="flex items-center gap-2.5">
                        <FolderOpen className="w-5 h-5 text-sky-400" />
                        <h3 className="text-sm font-bold text-slate-100 uppercase tracking-wider">
                          Lokasi Folder Game
                        </h3>
                      </div>
                      <p className="text-xs text-slate-400 mt-1">
                        Folder instalasi dan Documents game dideteksi otomatis. Klik Pilih jika lokasinya berbeda.
                      </p>
                    </div>
                    <div className="flex items-center gap-2">
                      <button
                        type="button"
                        onClick={() => {
                          refreshGameHomeDirs();
                          refreshSystemStatus();
                          notify("Mencari ulang folder game & Documents...");
                        }}
                        className="px-3 py-1.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-200 font-semibold text-xs flex items-center gap-1.5 transition-all cursor-pointer"
                      >
                        <RefreshCw className="w-3.5 h-3.5" />
                        <span>Deteksi Ulang</span>
                      </button>
                      <button
                        type="button"
                        onClick={handleSaveDirectories}
                        className="px-4 py-1.5 rounded-xl bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold text-xs flex items-center gap-1.5 shadow-lg shadow-sky-500/20 transition-all cursor-pointer"
                      >
                        <Save className="w-3.5 h-3.5" />
                        <span>Simpan Perubahan</span>
                      </button>
                    </div>
                  </div>

                  {/* ETS2 BLOCK */}
                  <div className="flex flex-col md:flex-row items-start gap-5 pt-4 border-t border-slate-800/80">
                    <div className="w-full md:w-36 shrink-0 flex flex-row md:flex-col items-center justify-between md:justify-center gap-2 pt-1">
                      <img
                        src="/images/ets2-logo.webp"
                        alt="ETS2"
                        className="h-12 md:h-14 w-auto object-contain drop-shadow-lg"
                      />
                      <span
                        className={`px-2 py-0.5 rounded-full text-[10px] font-bold border ${
                          ets2Detected?.is_installed
                            ? "bg-emerald-500/15 text-emerald-300 border-emerald-500/30"
                            : "bg-slate-800 text-slate-400 border-slate-700"
                        }`}
                      >
                        {ets2Detected?.is_installed ? "Terdeteksi" : "Belum Terdeteksi"}
                      </span>
                    </div>

                    <div className="flex-1 w-full space-y-3.5">
                      {/* ETS2 Install Dir */}
                      <div className="space-y-1.5">
                        <label className="text-xs font-semibold text-slate-300">
                          Folder Instalasi Game
                        </label>
                        <div className="flex items-center gap-1.5">
                          <input
                            type="text"
                            value={ets2InstallDisplay}
                            onChange={(e) => setCustomEts2Path(e.target.value)}
                            placeholder="Contoh: C:\Program Files (x86)\Steam\steamapps\common\Euro Truck Simulator 2"
                            className="flex-1 min-w-0 px-3.5 py-2.5 rounded-xl bg-slate-950/80 border border-slate-700 text-slate-100 text-xs font-mono focus:outline-none focus:border-sky-500"
                          />
                          {customEts2Path && (
                            <button
                              type="button"
                              onClick={() => handleClearDirectoryField("ets2_install")}
                              title="Reset ke deteksi otomatis"
                              className="px-3 py-2.5 rounded-xl bg-rose-600/90 hover:bg-rose-500 text-white text-xs font-bold transition-all cursor-pointer shrink-0"
                            >
                              <X className="w-3.5 h-3.5" />
                            </button>
                          )}
                          <button
                            type="button"
                            onClick={() => handleBrowseDirectory("ets2_install")}
                            className="px-3.5 py-2.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-100 text-xs font-semibold transition-all cursor-pointer whitespace-nowrap shrink-0"
                          >
                            Pilih
                          </button>
                        </div>
                      </div>

                      {/* ETS2 Home / Documents Dir */}
                      <div className="space-y-1.5">
                        <div className="flex items-center justify-between gap-2">
                          <label className="text-xs font-semibold text-slate-300">
                            Folder Documents Game
                          </label>
                          {detectedHomeInfo && (
                            <span
                              className={`text-[10px] font-semibold ${
                                detectedHomeInfo.ets2_home_valid ? "text-emerald-400" : "text-amber-400"
                              }`}
                            >
                              {detectedHomeInfo.ets2_home_valid
                                ? "● Folder profil game ditemukan"
                                : "● Folder profil belum ditemukan"}
                            </span>
                          )}
                        </div>
                        <div className="flex items-center gap-1.5">
                          <input
                            type="text"
                            value={ets2HomeDisplay}
                            onChange={(e) => setCustomEts2HomeDir(e.target.value)}
                            placeholder="Contoh: C:\Users\Username\Documents\Euro Truck Simulator 2"
                            className="flex-1 min-w-0 px-3.5 py-2.5 rounded-xl bg-slate-950/80 border border-slate-700 text-slate-100 text-xs font-mono focus:outline-none focus:border-sky-500"
                          />
                          {customEts2HomeDir && (
                            <button
                              type="button"
                              onClick={() => handleClearDirectoryField("ets2_home")}
                              title="Reset ke folder Documents bawaan"
                              className="px-3 py-2.5 rounded-xl bg-rose-600/90 hover:bg-rose-500 text-white text-xs font-bold transition-all cursor-pointer shrink-0"
                            >
                              <X className="w-3.5 h-3.5" />
                            </button>
                          )}
                          <button
                            type="button"
                            onClick={() => handleBrowseDirectory("ets2_home")}
                            className="px-3.5 py-2.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-100 text-xs font-semibold transition-all cursor-pointer whitespace-nowrap shrink-0"
                          >
                            Pilih
                          </button>
                        </div>
                      </div>
                    </div>
                  </div>

                  {/* ATS BLOCK */}
                  <div className="flex flex-col md:flex-row items-start gap-5 pt-5 border-t border-slate-800/80">
                    <div className="w-full md:w-36 shrink-0 flex flex-row md:flex-col items-center justify-between md:justify-center gap-2 pt-1">
                      <img
                        src="/images/ats-logo.webp"
                        alt="ATS"
                        className="h-12 md:h-14 w-auto object-contain drop-shadow-lg"
                      />
                      <span
                        className={`px-2 py-0.5 rounded-full text-[10px] font-bold border ${
                          atsDetected?.is_installed
                            ? "bg-emerald-500/15 text-emerald-300 border-emerald-500/30"
                            : "bg-slate-800 text-slate-400 border-slate-700"
                        }`}
                      >
                        {atsDetected?.is_installed ? "Terdeteksi" : "Belum Terdeteksi"}
                      </span>
                    </div>

                    <div className="flex-1 w-full space-y-3.5">
                      {/* ATS Install Dir */}
                      <div className="space-y-1.5">
                        <label className="text-xs font-semibold text-slate-300">
                          Folder Instalasi Game
                        </label>
                        <div className="flex items-center gap-1.5">
                          <input
                            type="text"
                            value={atsInstallDisplay}
                            onChange={(e) => setCustomAtsPath(e.target.value)}
                            placeholder="Contoh: C:\Program Files (x86)\Steam\steamapps\common\American Truck Simulator"
                            className="flex-1 min-w-0 px-3.5 py-2.5 rounded-xl bg-slate-950/80 border border-slate-700 text-slate-100 text-xs font-mono focus:outline-none focus:border-sky-500"
                          />
                          {customAtsPath && (
                            <button
                              type="button"
                              onClick={() => handleClearDirectoryField("ats_install")}
                              title="Reset ke deteksi otomatis"
                              className="px-3 py-2.5 rounded-xl bg-rose-600/90 hover:bg-rose-500 text-white text-xs font-bold transition-all cursor-pointer shrink-0"
                            >
                              <X className="w-3.5 h-3.5" />
                            </button>
                          )}
                          <button
                            type="button"
                            onClick={() => handleBrowseDirectory("ats_install")}
                            className="px-3.5 py-2.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-100 text-xs font-semibold transition-all cursor-pointer whitespace-nowrap shrink-0"
                          >
                            Pilih
                          </button>
                        </div>
                      </div>

                      {/* ATS Home / Documents Dir */}
                      <div className="space-y-1.5">
                        <div className="flex items-center justify-between gap-2">
                          <label className="text-xs font-semibold text-slate-300">
                            Folder Documents Game
                          </label>
                          {detectedHomeInfo && (
                            <span
                              className={`text-[10px] font-semibold ${
                                detectedHomeInfo.ats_home_valid ? "text-emerald-400" : "text-slate-500"
                              }`}
                            >
                              {detectedHomeInfo.ats_home_valid
                                ? "● Folder profil game ditemukan"
                                : "● Folder profil belum ditemukan"}
                            </span>
                          )}
                        </div>
                        <div className="flex items-center gap-1.5">
                          <input
                            type="text"
                            value={atsHomeDisplay}
                            onChange={(e) => setCustomAtsHomeDir(e.target.value)}
                            placeholder="Contoh: C:\Users\Username\Documents\American Truck Simulator"
                            className="flex-1 min-w-0 px-3.5 py-2.5 rounded-xl bg-slate-950/80 border border-slate-700 text-slate-100 text-xs font-mono focus:outline-none focus:border-sky-500"
                          />
                          {customAtsHomeDir && (
                            <button
                              type="button"
                              onClick={() => handleClearDirectoryField("ats_home")}
                              title="Reset ke folder Documents bawaan"
                              className="px-3 py-2.5 rounded-xl bg-rose-600/90 hover:bg-rose-500 text-white text-xs font-bold transition-all cursor-pointer shrink-0"
                            >
                              <X className="w-3.5 h-3.5" />
                            </button>
                          )}
                          <button
                            type="button"
                            onClick={() => handleBrowseDirectory("ats_home")}
                            className="px-3.5 py-2.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-100 text-xs font-semibold transition-all cursor-pointer whitespace-nowrap shrink-0"
                          >
                            Pilih
                          </button>
                        </div>
                      </div>
                    </div>
                  </div>

                  {/* MULTIPLAYER CLIENTS BLOCK */}
                  <div className="pt-5 border-t border-slate-800/80 space-y-4">
                    <h4 className="text-xs font-bold uppercase tracking-wider text-slate-400">
                      Launcher Multiplayer (Opsional)
                    </h4>

                    {/* TruckersMP */}
                    <div className="flex flex-col md:flex-row items-start md:items-center gap-4">
                      <div className="w-full md:w-36 shrink-0 flex items-center justify-between md:justify-center">
                        <img
                          src="/images/tmp_logo.png"
                          alt="TruckersMP"
                          className="h-9 w-auto object-contain"
                        />
                      </div>
                      <div className="flex-1 w-full space-y-1">
                        <label className="text-xs font-semibold text-slate-300">
                          Aplikasi TruckersMP
                        </label>
                        <div className="flex items-center gap-1.5">
                          <input
                            type="text"
                            value={tmpDisplay}
                            onChange={(e) => setCustomTruckersMpPath(e.target.value)}
                            placeholder="Contoh: C:\Program Files\TruckersMP Launcher\TruckersMP-Launcher.exe"
                            className="flex-1 min-w-0 px-3.5 py-2.5 rounded-xl bg-slate-950/80 border border-slate-700 text-slate-100 text-xs font-mono focus:outline-none focus:border-sky-500"
                          />
                          {customTruckersMpPath && (
                            <button
                              type="button"
                              onClick={() => handleClearDirectoryField("truckersmp")}
                              title="Reset ke deteksi otomatis"
                              className="px-3 py-2.5 rounded-xl bg-rose-600/90 hover:bg-rose-500 text-white text-xs font-bold transition-all cursor-pointer shrink-0"
                            >
                              <X className="w-3.5 h-3.5" />
                            </button>
                          )}
                          <button
                            type="button"
                            onClick={() => handleBrowseExecutable("truckersmp")}
                            className="px-3.5 py-2.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-100 text-xs font-semibold transition-all cursor-pointer whitespace-nowrap shrink-0"
                          >
                            Pilih
                          </button>
                        </div>
                      </div>
                    </div>

                    {/* HaulMP */}
                    <div className="flex flex-col md:flex-row items-start md:items-center gap-4">
                      <div className="w-full md:w-36 shrink-0 flex items-center justify-between md:justify-center">
                        <img
                          src="/images/haul_mp_logo.png"
                          alt="HaulMP"
                          className="h-7 w-auto object-contain"
                        />
                      </div>
                      <div className="flex-1 w-full space-y-1">
                        <label className="text-xs font-semibold text-slate-300">
                          Aplikasi HaulMP
                        </label>
                        <div className="flex items-center gap-1.5">
                          <input
                            type="text"
                            value={haulDisplay}
                            onChange={(e) => setCustomHaulMpPath(e.target.value)}
                            placeholder="Contoh: C:\Users\Username\AppData\Local\Programs\haulmp\haulmp.exe"
                            className="flex-1 min-w-0 px-3.5 py-2.5 rounded-xl bg-slate-950/80 border border-slate-700 text-slate-100 text-xs font-mono focus:outline-none focus:border-sky-500"
                          />
                          {customHaulMpPath && (
                            <button
                              type="button"
                              onClick={() => handleClearDirectoryField("haulmp")}
                              title="Reset ke deteksi otomatis"
                              className="px-3 py-2.5 rounded-xl bg-rose-600/90 hover:bg-rose-500 text-white text-xs font-bold transition-all cursor-pointer shrink-0"
                            >
                              <X className="w-3.5 h-3.5" />
                            </button>
                          )}
                          <button
                            type="button"
                            onClick={() => handleBrowseExecutable("haulmp")}
                            className="px-3.5 py-2.5 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-100 text-xs font-semibold transition-all cursor-pointer whitespace-nowrap shrink-0"
                          >
                            Pilih
                          </button>
                        </div>
                      </div>
                    </div>
                  </div>

                  {/* Tray on launch checkbox */}
                  <div
                    className="pt-4 border-t border-slate-800 flex items-center gap-2.5 cursor-pointer"
                    onClick={() => setHideToTrayOnLaunch(!hideToTrayOnLaunch)}
                  >
                    <input
                      type="checkbox"
                      checked={hideToTrayOnLaunch}
                      onChange={(e) => setHideToTrayOnLaunch(e.target.checked)}
                      className="rounded border-slate-700 text-sky-500 focus:ring-0 cursor-pointer"
                    />
                    <span className="text-xs text-slate-300">
                      Sembunyikan Nismara Companion ke area tray saat game dibuka
                    </span>
                  </div>
                </div>
              );
            })()}

            {/* DISCORD ACCOUNT & RICH PRESENCE CARD */}
            <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 space-y-5">
              <div className="flex flex-wrap items-center justify-between gap-3">
                <div>
                  <h3 className="text-sm font-bold text-slate-200 uppercase tracking-wider">
                    Akun Driver Discord
                  </h3>
                  <p className="text-xs text-slate-400 mt-0.5">
                    Masuk 1 klik lewat Discord agar data Companion dan tracker in-game tersambung otomatis.
                  </p>
                </div>

                {hasDriverToken ? (
                  <button
                    onClick={handleClearPluginToken}
                    className="px-3.5 py-2 rounded-xl bg-rose-500/15 hover:bg-rose-500/25 border border-rose-500/30 text-rose-300 font-semibold text-xs transition-all cursor-pointer"
                  >
                    Keluar Akun
                  </button>
                ) : discordLoginPending ? (
                  <div className="flex items-center gap-2">
                    <span className="px-3.5 py-2 rounded-xl bg-[#5865F2]/20 border border-[#5865F2]/40 text-indigo-300 text-xs font-semibold flex items-center gap-2">
                      <RefreshCw className="w-3.5 h-3.5 animate-spin" />
                      Menunggu Browser...
                    </span>
                    <button
                      onClick={handleCancelDiscordLogin}
                      className="px-3 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 text-slate-300 text-xs font-semibold cursor-pointer"
                    >
                      Batal
                    </button>
                  </div>
                ) : (
                  <button
                    onClick={handleStartDiscordLogin}
                    className="px-4 py-2 rounded-xl bg-[#5865F2] hover:bg-[#4752C4] text-white font-bold text-xs flex items-center gap-2 shadow-lg shadow-[#5865F2]/25 transition-all cursor-pointer"
                  >
                    <ExternalLink className="w-3.5 h-3.5" />
                    <span>Masuk dengan Discord</span>
                  </button>
                )}
              </div>

              {hasDriverToken && (
                <div className="px-4 py-3 rounded-xl bg-emerald-500/10 border border-emerald-500/30 flex items-center justify-between text-xs">
                  <span className="text-emerald-300 font-semibold flex items-center gap-2">
                    <ShieldCheck className="w-4 h-4" />
                    Terhubung sebagai {driverProfile?.name || "Driver Nismara"}
                  </span>
                  <span className="text-emerald-200/80 font-medium">Sesi Aktif (ETS2 & ATS)</span>
                </div>
              )}

              {discordRejected && (
                <div className="p-4 rounded-xl bg-amber-500/10 border border-amber-500/30 flex flex-col sm:flex-row sm:items-center justify-between gap-3">
                  <div className="flex items-start gap-2.5 text-amber-200 text-xs">
                    <AlertCircle className="w-4 h-4 text-amber-400 shrink-0 mt-0.5" />
                    <span>{discordRejected.message}</span>
                  </div>
                  <button
                    onClick={() => openUrl(discordRejected.inviteUrl).catch(() => window.open(discordRejected.inviteUrl, "_blank"))}
                    className="px-3.5 py-2 rounded-xl bg-[#5865F2] hover:bg-[#4752C4] text-white font-bold text-xs shrink-0 flex items-center gap-1.5 cursor-pointer"
                  >
                    <span>Gabung Discord</span>
                    <ExternalLink className="w-3.5 h-3.5" />
                  </button>
                </div>
              )}

              {/* Discord Rich Presence Toggle */}
              <div className="pt-4 border-t border-slate-800 flex items-center justify-between gap-4">
                <div className="space-y-0.5">
                  <h4 className="text-xs font-bold text-slate-200">Discord Rich Presence</h4>
                  <p className="text-[11px] text-slate-400">
                    Tampilkan rute, kendaraan, dan kecepatan di profil Discord saat ETS2 atau ATS sedang berjalan.
                  </p>
                </div>
                <button
                  type="button"
                  role="switch"
                  aria-checked={discordRpcEnabled}
                  onClick={() => handleToggleDiscordRpc(!discordRpcEnabled)}
                  className={`relative inline-flex h-6 w-11 shrink-0 items-center rounded-full transition-colors cursor-pointer ${
                    discordRpcEnabled ? "bg-[#5865F2]" : "bg-slate-700"
                  }`}
                >
                  <span
                    className={`inline-block h-4 w-4 transform rounded-full bg-white transition-transform ${
                      discordRpcEnabled ? "translate-x-6" : "translate-x-1"
                    }`}
                  />
                </button>
              </div>
            </div>

            {/* SYNC & UPDATE CARD */}
            <div className="p-6 rounded-2xl bg-slate-900/80 border border-slate-800 flex flex-wrap items-center justify-between gap-4">
              <div className="space-y-1.5">
                <h4 className="text-sm font-bold text-white">Update Aplikasi &amp; Tracker</h4>
                <p className="text-xs text-slate-400">
                  Cek versi terbaru Nismara Companion dan tracker in-game Anda.
                </p>
                <div className="flex flex-wrap items-center gap-2 pt-0.5 text-[11px] font-mono text-slate-400">
                  <span className="px-2 py-0.5 rounded-md bg-slate-800/80 border border-slate-700/80 text-slate-300">
                    Aplikasi: v{systemStatus?.companion_version || APP_VERSION}
                  </span>
                  <span className="px-2 py-0.5 rounded-md bg-slate-800/80 border border-slate-700/80 text-emerald-300">
                    Tracker: v{systemStatus?.plugin_version || APP_VERSION}
                  </span>
                  {systemPrereqs?.platform === "windows" && (
                    <span
                      className={`px-2 py-0.5 rounded-md border ${
                        systemPrereqs.vc_redist_ok
                          ? "bg-emerald-500/10 border-emerald-500/30 text-emerald-300"
                          : "bg-amber-500/15 border-amber-500/40 text-amber-300"
                      }`}
                    >
                      {systemPrereqs.vc_redist_ok
                        ? "Visual C++: Siap"
                        : "Visual C++: Perlu Diperbarui"}
                    </span>
                  )}
                </div>
              </div>

              <div className="flex flex-wrap items-center gap-2.5">
                <button
                  onClick={() =>
                    invoke("open_logs_folder").catch((err) => {
                      console.warn("[OpenLogs] error:", err);
                      notify("Gagal membuka folder log.", true);
                    })
                  }
                  className="px-3.5 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-200 text-xs font-semibold flex items-center gap-1.5 transition-all cursor-pointer"
                >
                  <FolderOpen className="w-3.5 h-3.5 text-amber-400" />
                  <span>Buka Folder Log</span>
                </button>

                {availablePluginUpdate?.available ? (
                  <button
                    onClick={() => setShowPluginUpdateModal(true)}
                    className="px-3.5 py-2 rounded-xl bg-emerald-500/20 hover:bg-emerald-500/30 border border-emerald-500/40 text-emerald-300 text-xs font-bold flex items-center gap-1.5 transition-all cursor-pointer"
                  >
                    <Download className="w-3.5 h-3.5" />
                    <span>Update Tracker v{availablePluginUpdate.latest_version}</span>
                  </button>
                ) : (
                  <button
                    onClick={() => handleAutoSyncPlugins(false)}
                    className="px-3.5 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 border border-slate-700 text-slate-200 text-xs font-semibold flex items-center gap-1.5 transition-all cursor-pointer"
                  >
                    <FolderSync className="w-3.5 h-3.5 text-sky-400" />
                    <span>Sync Tracker</span>
                  </button>
                )}

                <button
                  onClick={() => checkForUpdates(true)}
                  disabled={updateChecking}
                  className="px-3.5 py-2 rounded-xl bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold text-xs flex items-center gap-1.5 shadow-md shadow-sky-500/20 transition-all cursor-pointer disabled:opacity-50"
                >
                  <RefreshCw className={`w-3.5 h-3.5 ${updateChecking ? "animate-spin" : ""}`} />
                  <span>{updateChecking ? "Mengecek..." : "Cek Update"}</span>
                </button>
              </div>
            </div>
            </>
            )}
            </div>
          </div>
        )}
      </div>

      {/* ARTICLE READER MODAL */}
      {readingArticle && (
        <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/80 backdrop-blur-md p-4 sm:p-6 animate-in fade-in duration-150">
          <div className="w-full max-w-2xl max-h-[85vh] rounded-2xl bg-slate-900 border border-slate-700/80 shadow-2xl text-slate-200 relative flex flex-col overflow-hidden">
            <div className="p-5 border-b border-slate-800 flex items-center justify-between bg-slate-900/95 sticky top-0 z-10">
              <div className="flex items-center gap-2">
                <BookOpen className="w-5 h-5 text-sky-400" />
                <span className="text-sm font-bold text-white uppercase tracking-wider">
                  Nismara Gazette
                </span>
              </div>
              <button
                onClick={() => setReadingArticle(null)}
                className="p-1.5 rounded-lg text-slate-400 hover:text-white hover:bg-slate-800 transition-colors cursor-pointer"
              >
                <X className="w-5 h-5" />
              </button>
            </div>

            <div className="flex-1 overflow-y-auto p-6 space-y-5">
              {readingArticle.mainImage?.asset?._ref && (
                <div className="w-full h-64 rounded-xl overflow-hidden bg-slate-950">
                  <img
                    src={getSanityImageUrl(readingArticle.mainImage.asset._ref) || ""}
                    alt={readingArticle.title}
                    className="w-full h-full object-cover"
                  />
                </div>
              )}

              <div className="flex flex-wrap items-center justify-between gap-2 text-xs text-slate-400">
                <div className="flex flex-wrap gap-1.5">
                  {readingArticle.categories?.map((cat, idx) => (
                    <span
                      key={idx}
                      className={`px-2.5 py-0.5 rounded-md text-[10px] font-bold uppercase tracking-wider border ${getCategoryColor(
                        cat.title,
                      )}`}
                    >
                      {cat.title}
                    </span>
                  ))}
                </div>
                <div className="flex items-center gap-1">
                  <Calendar className="w-3.5 h-3.5 text-slate-500" />
                  <span>{formatNewsDate(readingArticle.publishedAt)}</span>
                </div>
              </div>

              <h2 className="text-2xl font-bold text-white leading-snug">
                {readingArticle.title}
              </h2>

              <div className="text-sm text-slate-300 leading-relaxed whitespace-pre-line space-y-4 font-sans">
                {extractBlockText(readingArticle.body) ||
                  readingArticle.seoDescription ||
                  "Isi artikel tidak tersedia."}
              </div>
            </div>

            <div className="p-4 bg-slate-950/80 border-t border-slate-800 flex items-center justify-between text-xs text-slate-400">
              <span>Publikasi resmi Nismara Group</span>
              {readingArticle.slug?.current && (
                <button
                  onClick={() => {
                    const url = `https://transport.nismara.web.id/articles/${readingArticle.slug?.current}`;
                    openUrl(url).catch(() => window.open(url, "_blank"));
                  }}
                  className="px-4 py-2 rounded-lg bg-sky-600 hover:bg-sky-500 text-white font-bold flex items-center gap-1.5 transition-all cursor-pointer shadow-md shadow-sky-600/20"
                >
                  <span>Buka di Browser</span>
                  <ExternalLink className="w-3.5 h-3.5" />
                </button>
              )}
            </div>
          </div>
        </div>
      )}

      {/* EVENT DETAIL MODAL */}
      {selectedEventDetail && (
        <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/80 backdrop-blur-md p-4 sm:p-6 animate-in fade-in duration-150">
          <div className="w-full max-w-2xl max-h-[85vh] rounded-2xl bg-slate-900 border border-slate-700/80 shadow-2xl text-slate-200 relative flex flex-col overflow-hidden">
            <div className="p-5 border-b border-slate-800 flex items-center justify-between bg-slate-900/95 sticky top-0 z-10">
              <div className="flex items-center gap-2">
                <Trophy className="w-5 h-5 text-amber-400" />
                <span className="text-sm font-bold text-white uppercase tracking-wider">
                  Rincian {selectedEventDetail.typeLabel}
                </span>
              </div>
              <button
                onClick={() => setSelectedEventDetail(null)}
                className="p-1.5 rounded-lg text-slate-400 hover:text-white hover:bg-slate-800 transition-colors cursor-pointer"
              >
                <X className="w-5 h-5" />
              </button>
            </div>

            <div className="flex-1 overflow-y-auto p-6 space-y-5">
              {selectedEventDetail.imageUrl && (
                <div className="w-full h-52 rounded-xl overflow-hidden bg-slate-950">
                  <img
                    src={selectedEventDetail.imageUrl}
                    alt={selectedEventDetail.title}
                    className="w-full h-full object-cover"
                  />
                </div>
              )}

              <div className="flex flex-wrap items-center justify-between gap-2 text-xs text-slate-400">
                <div className="flex items-center gap-2">
                  <span className={`px-2.5 py-0.5 rounded-md text-[10px] font-bold uppercase tracking-wider border ${selectedEventDetail.badgeColor}`}>
                    {selectedEventDetail.typeLabel}
                  </span>
                  {selectedEventDetail.isActive ? (
                    <span className="px-2 py-0.5 rounded-md text-[10px] font-bold bg-emerald-500/20 text-emerald-400 border border-emerald-500/30 flex items-center gap-1">
                      <span className="w-1.5 h-1.5 rounded-full bg-emerald-400 animate-pulse" />
                      SEDANG BERLANGSUNG
                    </span>
                  ) : (
                    <span className="px-2 py-0.5 rounded-md text-[10px] font-bold bg-slate-800 text-slate-400">
                      EVENT SELESAI
                    </span>
                  )}
                </div>

                <div className="flex items-center gap-1">
                  <Calendar className="w-3.5 h-3.5 text-slate-500" />
                  <span>
                    {formatNewsDate(selectedEventDetail.startDate || "")}
                    {selectedEventDetail.endDate ? ` - ${formatNewsDate(selectedEventDetail.endDate)}` : ""}
                  </span>
                </div>
              </div>

              <h2 className="text-2xl font-bold text-white leading-snug">
                {selectedEventDetail.title}
              </h2>

              {selectedEventDetail.description && (
                <p className="text-sm text-slate-300 leading-relaxed whitespace-pre-line">
                  {selectedEventDetail.description}
                </p>
              )}

              {/* CONTRACT DETAIL STATS */}
              {selectedEventDetail.type === "CONTRACT" && selectedEventDetail.stats && (
                <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 space-y-3">
                  <h4 className="text-xs font-bold text-sky-400 uppercase tracking-wider">
                    Statistik Kontrak Komunitas
                  </h4>
                  <div className="grid grid-cols-2 sm:grid-cols-4 gap-3 text-center">
                    <div className="p-2.5 rounded-lg bg-slate-900 border border-slate-800/80">
                      <span className="block text-slate-400 text-[10px]">Total Kontrak</span>
                      <span className="text-sm font-bold text-white">
                        {selectedEventDetail.stats.completedContracts ?? 0} Selesai
                      </span>
                    </div>
                    <div className="p-2.5 rounded-lg bg-slate-900 border border-slate-800/80">
                      <span className="block text-slate-400 text-[10px]">Total Jarak</span>
                      <span className="text-sm font-bold text-white">
                        {(selectedEventDetail.stats.totalDistanceKm ?? 0).toLocaleString()} km
                      </span>
                    </div>
                    <div className="p-2.5 rounded-lg bg-slate-900 border border-slate-800/80">
                      <span className="block text-slate-400 text-[10px]">Total Muatan</span>
                      <span className="text-sm font-bold text-white">
                        {(selectedEventDetail.stats.totalMassTons ?? 0).toLocaleString()} Ton
                      </span>
                    </div>
                    <div className="p-2.5 rounded-lg bg-slate-900 border border-slate-800/80">
                      <span className="block text-slate-400 text-[10px]">Total NC Diperoleh</span>
                      <span className="text-sm font-bold text-emerald-400">
                        {(selectedEventDetail.stats.totalNCEarned ?? 0).toLocaleString()} NC
                      </span>
                    </div>
                  </div>
                </div>
              )}

              {/* COUPON DETAIL */}
              {selectedEventDetail.type === "COUPON" && selectedEventDetail.couponCode && (
                <div className="p-5 rounded-2xl bg-gradient-to-r from-amber-500/15 via-amber-500/10 to-amber-500/5 border border-amber-500/40 space-y-4">
                  <div className="flex items-center justify-between">
                    <div>
                      <span className="text-[11px] text-amber-300 font-semibold block uppercase">
                        Tiket Kupon Eksklusif
                      </span>
                      <span className="font-mono text-2xl font-bold text-white tracking-widest">
                        {selectedEventDetail.couponCode}
                      </span>
                    </div>
                    <button
                      onClick={() => handleCopyCouponCode(selectedEventDetail.couponCode || "")}
                      className="px-4 py-2 rounded-xl bg-amber-500 hover:bg-amber-400 text-slate-950 font-bold text-xs flex items-center gap-1.5 transition-all cursor-pointer shadow-lg shadow-amber-500/20"
                    >
                      {copiedCouponCode === selectedEventDetail.couponCode ? (
                        <>
                          <Check className="w-4 h-4" />
                          <span>Kode Tersalin</span>
                        </>
                      ) : (
                        <>
                          <Copy className="w-4 h-4" />
                          <span>Salin Kode</span>
                        </>
                      )}
                    </button>
                  </div>
                </div>
              )}

              {/* GIVEAWAY DETAIL */}
              {selectedEventDetail.type === "GIVEAWAY" && (
                <div className="space-y-4">
                  {selectedEventDetail.quests && selectedEventDetail.quests.length > 0 && (
                    <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 space-y-3">
                      <h4 className="text-xs font-bold text-amber-400 uppercase tracking-wider flex items-center gap-1.5">
                        <Sparkles className="w-3.5 h-3.5" />
                        <span>Daftar Misi</span>
                      </h4>
                      <div className="space-y-2">
                        {selectedEventDetail.quests.map((q, idx) => (
                          <div
                            key={idx}
                            className="p-3 rounded-lg bg-slate-900/80 border border-slate-800 text-xs flex items-center justify-between"
                          >
                            <div>
                              <span className="font-semibold text-white block">{q.title}</span>
                              <span className="text-slate-400">{q.description}</span>
                            </div>
                            <span className="px-2.5 py-1 rounded bg-amber-500/15 text-amber-300 font-mono font-bold text-[11px] shrink-0">
                              +{q.rewardTickets} Tiket
                            </span>
                          </div>
                        ))}
                      </div>
                    </div>
                  )}

                  {selectedEventDetail.prizes && selectedEventDetail.prizes.length > 0 && (
                    <div className="p-4 rounded-xl bg-slate-950/70 border border-slate-800 space-y-3">
                      <h4 className="text-xs font-bold text-emerald-400 uppercase tracking-wider flex items-center gap-1.5">
                        <Gift className="w-3.5 h-3.5" />
                        <span>Tingkat Hadiah Pemenang</span>
                      </h4>
                      <div className="grid grid-cols-1 sm:grid-cols-2 gap-2.5">
                        {selectedEventDetail.prizes.map((p, idx) => (
                          <div
                            key={idx}
                            className="p-3 rounded-lg bg-slate-900/80 border border-slate-800 text-xs space-y-1"
                          >
                            <span className="font-bold text-amber-300 block">{p.tierTitle}</span>
                            {p.rewards.map((r, rIdx) => (
                              <span key={rIdx} className="text-slate-300 block">
                                • {r.title} {r.amount ? `(${r.amount.toLocaleString()} NC)` : ""}
                              </span>
                            ))}
                          </div>
                        ))}
                      </div>
                    </div>
                  )}
                </div>
              )}
            </div>

            <div className="p-4 bg-slate-950/80 border-t border-slate-800 flex items-center justify-between text-xs text-slate-400">
              <span>Event resmi Nismara VTC</span>
              <button
                onClick={() => setSelectedEventDetail(null)}
                className="px-4 py-2 rounded-lg bg-slate-800 hover:bg-slate-700 text-slate-200 font-bold transition-all cursor-pointer"
              >
                Tutup
              </button>
            </div>
          </div>
        </div>
      )}

      {/* PLUGIN UPDATE CONFIRMATION MODAL */}
      {showPluginUpdateModal && availablePluginUpdate?.available && !showUpdateModal && (
        <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/80 backdrop-blur-md p-4 animate-in fade-in duration-150">
          <div className="w-full max-w-md rounded-2xl bg-slate-900 border border-emerald-500/40 p-6 shadow-2xl text-slate-200 space-y-5">
            <div className="flex items-center gap-3">
              <div className="w-10 h-10 rounded-xl bg-emerald-500/20 border border-emerald-500/40 flex items-center justify-center text-emerald-400">
                <FolderSync className="w-5 h-5" />
              </div>
              <div>
                <h3 className="text-base font-bold text-white">Update Tracker Tersedia</h3>
                <div className="flex items-center gap-2 text-xs font-mono text-emerald-400">
                  <span>
                    v{availablePluginUpdate.current_version} -&gt; v{availablePluginUpdate.latest_version}
                  </span>
                  {availablePluginUpdate.download_size_bytes > 0 && (
                    <span className="text-slate-400">
                      ({(availablePluginUpdate.download_size_bytes / (1024 * 1024)).toFixed(1)} MB)
                    </span>
                  )}
                </div>
              </div>
            </div>

            <p className="text-xs text-slate-300 leading-relaxed">
              Update tracker in-game sudah siap dipasang. Nismara Companion tidak perlu di-reinstall atau di-restart.
            </p>

            {availablePluginUpdate.notes && (
              <div className="p-3 rounded-xl bg-slate-950/70 border border-slate-800 text-xs text-slate-300 leading-relaxed max-h-36 overflow-y-auto whitespace-pre-line">
                {availablePluginUpdate.notes}
              </div>
            )}

            <div className="pt-2 flex items-center justify-end gap-3">
              <button
                onClick={() => setShowPluginUpdateModal(false)}
                disabled={pluginUpdating}
                className="px-4 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 text-slate-300 text-xs font-semibold cursor-pointer disabled:opacity-50"
              >
                Nanti
              </button>
              <button
                onClick={handleApplyPluginUpdate}
                disabled={pluginUpdating}
                className="px-4 py-2 rounded-xl bg-emerald-500 hover:bg-emerald-400 text-slate-950 font-bold text-xs flex items-center gap-2 cursor-pointer shadow-lg shadow-emerald-500/20 disabled:opacity-50"
              >
                <Download className={`w-3.5 h-3.5 ${pluginUpdating ? "animate-bounce" : ""}`} />
                <span>{pluginUpdating ? "Memasang..." : "Update Tracker"}</span>
              </button>
            </div>
          </div>
        </div>
      )}

      {/* UPDATE MODAL */}
      {showUpdateModal && availableUpdate && (
        <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/80 backdrop-blur-md p-4 animate-in fade-in duration-150">
          <div className="w-full max-w-md rounded-2xl bg-slate-900 border border-sky-500/40 p-6 shadow-2xl text-slate-200 space-y-5">
            <div className="flex items-center gap-3">
              <div className="w-10 h-10 rounded-xl bg-sky-500/20 border border-sky-500/40 flex items-center justify-center text-sky-400">
                <Download className="w-5 h-5" />
              </div>
              <div>
                <h3 className="text-base font-bold text-white">Update Tersedia</h3>
                <span className="text-xs text-sky-400 font-mono">v{availableUpdate.version}</span>
              </div>
            </div>

            <p className="text-xs text-slate-300 leading-relaxed">
              Versi terbaru Nismara Companion sudah tersedia dengan perbaikan dan peningkatan performa.
            </p>

            {downloadProgress && (
              <div className="space-y-2">
                <div className="w-full h-2 rounded-full bg-slate-800 overflow-hidden">
                  <div
                    className="h-full bg-sky-500 transition-all duration-200"
                    style={{
                      width: `${
                        downloadProgress.total > 0
                          ? Math.round((downloadProgress.downloaded / downloadProgress.total) * 100)
                          : 50
                      }%`,
                    }}
                  />
                </div>
                <div className="flex justify-between text-[11px] text-slate-400 font-mono">
                  <span>Mengunduh update...</span>
                  <span>
                    {Math.round(downloadProgress.downloaded / 1024 / 1024)} MB
                    {downloadProgress.total > 0 ? ` / ${Math.round(downloadProgress.total / 1024 / 1024)} MB` : ""}
                  </span>
                </div>
              </div>
            )}

            <div className="pt-2 flex items-center justify-end gap-3">
              <button
                onClick={() => setShowUpdateModal(false)}
                disabled={updateDownloading}
                className="px-4 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 text-slate-300 text-xs font-semibold cursor-pointer disabled:opacity-50"
              >
                Nanti
              </button>
              <button
                onClick={handleApplyUpdate}
                disabled={updateDownloading}
                className="px-4 py-2 rounded-xl bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold text-xs flex items-center gap-2 cursor-pointer shadow-lg shadow-sky-500/20 disabled:opacity-50"
              >
                <Download className="w-3.5 h-3.5" />
                <span>{updateDownloading ? "Menginstal..." : "Update & Restart"}</span>
              </button>
            </div>
          </div>
        </div>
      )}

      {/* ABOUT MODAL (REFINED: WITH NISMARA GROUP LOGO.SVG, VERSION ONLY, NO AI JARGON) */}
      {showAboutModal && (
        <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/80 backdrop-blur-md p-4 animate-in fade-in duration-150">
          <div className="w-full max-w-md rounded-2xl bg-slate-900 border border-slate-700/80 p-6 shadow-2xl text-slate-200 space-y-5">
            <div className="flex items-center justify-between pb-3 border-b border-slate-800">
              <h3 className="text-base font-bold text-white">Tentang Nismara Companion</h3>
              <button
                onClick={() => setShowAboutModal(false)}
                className="p-1 rounded-lg text-slate-400 hover:text-white hover:bg-slate-800 transition-colors cursor-pointer"
              >
                <X className="w-4 h-4" />
              </button>
            </div>

            <div className="space-y-4">
              {/* Nismara Group Logo Vector */}
              <div className="w-full py-4 px-6 rounded-xl bg-slate-950/80 border border-slate-800 flex items-center justify-center">
                <img
                  src="/nismara-group-logo.svg"
                  alt="Nismara Group"
                  className="w-48 h-auto object-contain filter drop-shadow"
                />
              </div>

              <p className="text-xs text-slate-300 leading-relaxed text-center">
                <strong>Nismara Companion</strong> adalah aplikasi pendamping resmi VTC Nismara Transport untuk Euro Truck Simulator 2 dan American Truck Simulator.
              </p>

              <div className="p-3.5 rounded-xl bg-slate-950/70 border border-slate-800/80 flex items-center justify-between text-xs font-mono">
                <span className="text-slate-400">Versi Aplikasi:</span>
                <span className="text-sky-400 font-bold">v{APP_VERSION}</span>
              </div>
            </div>

            <div className="pt-2 flex justify-end">
              <button
                onClick={() => setShowAboutModal(false)}
                className="px-4 py-2 rounded-xl bg-slate-800 hover:bg-slate-700 text-slate-200 text-xs font-bold cursor-pointer"
              >
                Tutup
              </button>
            </div>
          </div>
        </div>
      )}
    </div>
  );

  // RENDER HERO CARD FOR SINGLEPLAYER GAMES (ETS2 / ATS)
  function renderGameHeroColumn(game: GameInfo) {
    const isEts2 = game.id === "ets2";
    const isAts = game.id === "ats";

    const bgImage = isEts2
      ? "/images/ets2_truck_images.webp"
      : isAts
      ? "/images/ats_truck_images.webp"
      : "/launcher-bg.jpg";

    // Center focal point on the truck cab for each artwork
    const bgPosition = isEts2 ? "58% 50%" : isAts ? "50% 48%" : "50% 50%";

    return (
      <div className="relative h-full w-full flex flex-col justify-between p-6 overflow-hidden group select-none">
        {/* Background Artwork with Smooth Hover Zoom */}
        <div
          className="absolute inset-0 bg-cover transition-transform duration-700 group-hover:scale-105 pointer-events-none"
          style={{
            backgroundImage: `url('${bgImage}'), url('/launcher-bg.jpg')`,
            backgroundPosition: bgPosition,
          }}
        />
        {/* Balanced Top & Bottom Scrim (keeps truck artwork vivid in the middle) */}
        <div className="absolute inset-0 bg-gradient-to-b from-[#070b13]/80 via-transparent via-45% to-[#070b13]/95 pointer-events-none" />

        {/* Top Centered Brand Header + Status Pill */}
        <div className="relative z-10 flex flex-col items-center text-center gap-2.5">
          <div className="w-full flex justify-end">
            {game.is_running ? (
              <div className="flex items-center gap-1.5 px-2.5 py-1 rounded-full bg-emerald-500/20 border border-emerald-400/45 text-emerald-300 text-[11px] font-semibold backdrop-blur-md shadow-sm">
                <span className="w-1.5 h-1.5 rounded-full bg-emerald-400 animate-pulse" />
                <span>In-Game Aktif</span>
              </div>
            ) : (
              <div className="flex items-center gap-1.5 px-2.5 py-1 rounded-full bg-slate-950/75 border border-white/15 text-slate-200 text-[11px] font-medium backdrop-blur-md">
                <span>Siap Main</span>
              </div>
            )}
          </div>

          {isEts2 && (
            <img
              src="/images/ets2-logo.webp"
              alt="Euro Truck Simulator 2"
              className="h-16 w-auto object-contain drop-shadow-[0_4px_16px_rgba(0,0,0,0.8)]"
            />
          )}
          {isAts && (
            <img
              src="/images/ats-logo.webp"
              alt="American Truck Simulator"
              className="h-16 w-auto object-contain drop-shadow-[0_4px_16px_rgba(0,0,0,0.8)]"
            />
          )}
          <p className="text-sm font-bold text-white tracking-wide drop-shadow-[0_2px_8px_rgba(0,0,0,0.9)]">
            {game.name}
          </p>
        </div>

        {/* Bottom Content Area */}
        <div className="relative z-10 flex flex-col gap-3 w-full">
          {(isEts2 || isAts) && (
            <div className="flex items-center justify-center gap-2 text-[11px] font-medium text-slate-200 bg-slate-950/65 border border-white/10 rounded-xl px-3 py-1.5 backdrop-blur-md">
              <span
                className={`w-2 h-2 rounded-full shrink-0 ${
                  game.plugin_outdated
                    ? "bg-amber-400 animate-pulse"
                    : game.plugin_installed
                    ? "bg-emerald-400"
                    : "bg-slate-400"
                }`}
              />
              <span className="truncate">
                {game.plugin_outdated
                  ? "Update Tracker Tersedia"
                  : game.plugin_installed
                  ? `Tracker Aktif (v${systemStatus?.plugin_version || APP_VERSION})`
                  : "Tracker Belum Terpasang"}
              </span>
            </div>
          )}

          <div className="flex items-center gap-2.5">
            <button
              onClick={() => handleLaunchClient(game.id)}
              disabled={loadingAction === `launch_${game.id}`}
              className="flex-1 py-3 px-4 rounded-xl bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold text-sm flex items-center justify-center gap-2 transition-all cursor-pointer shadow-xl shadow-sky-500/25 disabled:opacity-50"
            >
              <Play className="w-4 h-4 fill-current shrink-0" />
              <span className="truncate">
                {game.is_running
                  ? "Fokus Jendela Game"
                  : isEts2
                  ? "Mainkan ETS2"
                  : isAts
                  ? "Mainkan ATS"
                  : `Mainkan ${game.name}`}
              </span>
            </button>

            {(isEts2 || isAts) && (!game.plugin_installed || game.plugin_outdated) && (
              <button
                onClick={() => handleInstallPlugin(game.id)}
                disabled={loadingAction === `install_${game.id}`}
                className="py-3 px-3.5 rounded-xl bg-emerald-500/20 hover:bg-emerald-500/30 border border-emerald-500/40 text-emerald-300 font-semibold text-xs transition-all cursor-pointer shrink-0"
                title="Pasang atau update tracker in-game"
              >
                <FolderSync className="w-4 h-4" />
              </button>
            )}
          </div>
        </div>
      </div>
    );
  }

  // RENDER UNIFIED MULTIPLAYER CARD (STACKED TRUCKERSMP & HAULMP OVER NISMARA ARTWORK)
  function renderMultiplayerColumn(mpGames: GameInfo[]) {
    const anyRunning = mpGames.some((g) => g.is_running);

    return (
      <div className="relative h-full w-full flex flex-col justify-between p-6 overflow-hidden group select-none">
        {/* Background Artwork */}
        <div
          className="absolute inset-0 bg-cover transition-transform duration-700 group-hover:scale-105 pointer-events-none"
          style={{
            backgroundImage: `url('/images/multiplayer_imanges.webp'), url('/launcher-bg.jpg')`,
            backgroundPosition: "52% 48%",
          }}
        />
        {/* Balanced Top & Bottom Scrim (keeps Nismara Scania cab & lightbox sharp in center) */}
        <div className="absolute inset-0 bg-gradient-to-b from-[#070b13]/80 via-transparent via-40% to-[#070b13]/95 pointer-events-none" />

        {/* Top Centered Multiplayer Header */}
        <div className="relative z-10 flex flex-col items-center text-center gap-2.5">
          <div className="w-full flex justify-end">
            {anyRunning ? (
              <div className="flex items-center gap-1.5 px-2.5 py-1 rounded-full bg-emerald-500/20 border border-emerald-400/45 text-emerald-300 text-[11px] font-semibold backdrop-blur-md shadow-sm">
                <span className="w-1.5 h-1.5 rounded-full bg-emerald-400 animate-pulse" />
                <span>Multiplayer Aktif</span>
              </div>
            ) : (
              <div className="flex items-center gap-1.5 px-2.5 py-1 rounded-full bg-slate-950/75 border border-white/15 text-slate-200 text-[11px] font-medium backdrop-blur-md">
                <span>{mpGames.length} Launcher Siap</span>
              </div>
            )}
          </div>

          <div className="w-full pt-1">
            <h3 className="text-lg font-extrabold tracking-wide text-white drop-shadow-[0_2px_10px_rgba(0,0,0,0.9)]">
              Multiplayer
            </h3>
            <div className="mt-2.5 h-px w-full bg-gradient-to-r from-transparent via-white/25 to-transparent" />
          </div>
        </div>

        {/* Bottom Stacked Multiplayer Client Cards (TruckersMP / HaulMP) */}
        <div className="relative z-10 flex flex-col gap-3 w-full">
          {mpGames.map((mpGame) => {
            const isTruckersMp = mpGame.id === "truckersmp";
            const isLaunching = loadingAction === `launch_${mpGame.id}`;

            return (
              <button
                key={mpGame.id}
                type="button"
                onClick={() => handleLaunchClient(mpGame.id)}
                disabled={isLaunching}
                className="group/mp relative w-full rounded-2xl border border-white/12 bg-[#070b13]/72 hover:bg-[#0c1424]/88 hover:border-sky-400/55 backdrop-blur-md px-5 py-4 transition-all duration-200 cursor-pointer shadow-xl shadow-black/40 disabled:opacity-50"
              >
                <div className="flex flex-col items-center gap-2.5">
                  <img
                    src={isTruckersMp ? "/images/tmp_logo.png" : "/images/haul_mp_logo.png"}
                    alt={isTruckersMp ? "TruckersMP" : "HaulMP"}
                    className={`${
                      isTruckersMp ? "h-11" : "h-9 my-1"
                    } w-auto max-w-[170px] object-contain drop-shadow-[0_2px_10px_rgba(0,0,0,0.85)] transition-transform duration-200 group-hover/mp:scale-105`}
                  />

                  <div className="w-full flex items-center justify-between pt-0.5">
                    <span className="text-[11px] font-semibold text-slate-400">
                      {mpGame.is_running ? (
                        <span className="inline-flex items-center gap-1.5 text-emerald-300">
                          <span className="w-1.5 h-1.5 rounded-full bg-emerald-400 animate-pulse" />
                          Aktif
                        </span>
                      ) : (
                        "Siap Main"
                      )}
                    </span>

                    <span className="text-xs font-bold text-white tracking-wide">
                      {mpGame.is_running
                        ? "Fokus Jendela"
                        : isTruckersMp
                        ? "TruckersMP"
                        : "HaulMP"}
                    </span>

                    <span className="w-7 h-7 rounded-lg bg-sky-500/15 border border-sky-400/35 text-sky-400 group-hover/mp:bg-sky-500 group-hover/mp:text-slate-950 flex items-center justify-center transition-colors">
                      <Play className="w-3.5 h-3.5 fill-current ml-0.5" />
                    </span>
                  </div>
                </div>
              </button>
            );
          })}
        </div>
      </div>
    );
  }
}
