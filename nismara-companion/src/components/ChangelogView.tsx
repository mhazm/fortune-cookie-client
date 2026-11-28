import { useEffect, useMemo, useState } from "react";
import { openUrl } from "@tauri-apps/plugin-opener";
import {
  ArrowUpRight,
  Check,
  ChevronDown,
  ChevronsDownUp,
  ChevronsUpDown,
  Copy,
  ExternalLink,
  Info,
  RefreshCw,
  ScrollText,
  Sparkles,
  TrendingUp,
  Wrench,
} from "lucide-react";

export type ChangelogProduct = "web" | "natasya" | "tracker";

export interface ChangelogEntryItem {
  _id: string;
  product: ChangelogProduct;
  version: string;
  title: string;
  summary: string;
  releaseDate: string;
  status: string;
  sections: {
    added: string[];
    improved: string[];
    fixed: string[];
  };
  articleUrl?: string | null;
  highlightFeatureUrl?: string | null;
  highlightFeatureLabel?: string | null;
  publishedAt?: string | null;
}

export type EntriesByProduct = Record<ChangelogProduct, ChangelogEntryItem[]>;

type SectionKey = "added" | "improved" | "fixed";

const PRODUCT_TABS: {
  id: ChangelogProduct;
  label: string;
  notice: string;
}[] = [
  {
    id: "web",
    label: "Website Transport",
    notice:
      "Pembaruan website diterapkan langsung secara otomatis di transport.nismara.web.id.",
  },
  {
    id: "natasya",
    label: "Bot Natasya",
    notice:
      "Pembaruan Bot Natasya (sebelumnya Silvia) aktif langsung di server Discord Nismara Transport.",
  },
  {
    id: "tracker",
    label: "Nismara Companion",
    notice:
      "Pembaruan aplikasi desktop Nismara Companion dan plugin telemetri in-game ETS2 / ATS.",
  },
];

const SECTION_META: Record<
  SectionKey,
  { label: string; dotClass: string; icon: typeof Sparkles }
> = {
  added: {
    label: "Fitur Baru",
    dotClass: "bg-emerald-400",
    icon: Sparkles,
  },
  improved: {
    label: "Peningkatan",
    dotClass: "bg-sky-400",
    icon: TrendingUp,
  },
  fixed: {
    label: "Perbaikan",
    dotClass: "bg-amber-400",
    icon: Wrench,
  },
};

function formatDateWIB(iso: string): string {
  try {
    const dt = new Date(iso);
    if (Number.isNaN(dt.getTime())) return iso;
    return dt.toLocaleDateString("id-ID", {
      day: "numeric",
      month: "long",
      year: "numeric",
      timeZone: "Asia/Jakarta",
    });
  } catch {
    return iso;
  }
}

function buildCountSentence(sections: ChangelogEntryItem["sections"]): string {
  const parts: string[] = [];
  if (sections.added.length > 0) parts.push(`${sections.added.length} fitur baru`);
  if (sections.improved.length > 0) parts.push(`${sections.improved.length} peningkatan`);
  if (sections.fixed.length > 0) parts.push(`${sections.fixed.length} perbaikan`);
  if (parts.length === 0) return "";
  if (parts.length === 1) return `Mencakup ${parts[0]}.`;
  const last = parts.pop();
  return `Mencakup ${parts.join(", ")}, dan ${last}.`;
}

function resolveExternalHref(rawUrl: string): string {
  const trimmed = rawUrl.trim();
  if (/^https?:\/\//i.test(trimmed)) return trimmed;
  return `https://transport.nismara.web.id${trimmed.startsWith("/") ? "" : "/"}${trimmed}`;
}

interface ChangelogViewProps {
  entriesByProduct: EntriesByProduct;
  loading: boolean;
  onRefresh: () => void;
}

export default function ChangelogView({
  entriesByProduct,
  loading,
  onRefresh,
}: ChangelogViewProps) {
  const [selectedProduct, setSelectedProduct] = useState<ChangelogProduct>("tracker");
  const [openSections, setOpenSections] = useState<Record<string, boolean>>({});
  const [activeAnchor, setActiveAnchor] = useState<string>("");
  const [copiedMd, setCopiedMd] = useState(false);
  const [autoPicked, setAutoPicked] = useState(false);

  // If "tracker" has no published entries yet on initial load, switch smoothly to the first non-empty tab
  useEffect(() => {
    if (autoPicked) return;
    const total =
      entriesByProduct.web.length +
      entriesByProduct.natasya.length +
      entriesByProduct.tracker.length;
    if (total === 0) return;
    if (entriesByProduct.tracker.length === 0) {
      if (entriesByProduct.web.length > 0) setSelectedProduct("web");
      else if (entriesByProduct.natasya.length > 0) setSelectedProduct("natasya");
    }
    setAutoPicked(true);
  }, [entriesByProduct, autoPicked]);

  const entries = useMemo(
    () => entriesByProduct[selectedProduct] || [],
    [entriesByProduct, selectedProduct]
  );

  const activeMeta = useMemo(
    () => PRODUCT_TABS.find((t) => t.id === selectedProduct) || PRODUCT_TABS[0],
    [selectedProduct]
  );

  // Open latest release sections by default when switching product tab
  useEffect(() => {
    const defaults: Record<string, boolean> = {};
    if (entries[0]) {
      const latest = entries[0];
      defaults[`${latest._id}:added`] = true;
      defaults[`${latest._id}:improved`] = true;
      defaults[`${latest._id}:fixed`] = true;
      setActiveAnchor(`cl-v${latest.version}`);
    } else {
      setActiveAnchor("");
    }
    setOpenSections(defaults);
  }, [selectedProduct, entries]);

  const allSectionKeys = useMemo(() => {
    const keys: string[] = [];
    for (const entry of entries) {
      (["added", "improved", "fixed"] as SectionKey[]).forEach((sec) => {
        if (entry.sections[sec]?.length > 0) {
          keys.push(`${entry._id}:${sec}`);
        }
      });
    }
    return keys;
  }, [entries]);

  const isAllExpanded =
    allSectionKeys.length > 0 && allSectionKeys.every((k) => Boolean(openSections[k]));

  const handleToggleAll = () => {
    if (isAllExpanded) {
      setOpenSections({});
    } else {
      const next: Record<string, boolean> = {};
      for (const k of allSectionKeys) next[k] = true;
      setOpenSections(next);
    }
  };

  const handleToggleSection = (entryId: string, sec: SectionKey) => {
    const key = `${entryId}:${sec}`;
    setOpenSections((prev) => ({ ...prev, [key]: !prev[key] }));
  };

  const handleJump = (anchorId: string) => {
    setActiveAnchor(anchorId);
    const el = document.getElementById(anchorId);
    if (el) {
      el.scrollIntoView({ behavior: "smooth", block: "start" });
    }
  };

  const handleCopyMarkdown = async () => {
    try {
      const lines: string[] = [`# Catatan Perubahan — ${activeMeta.label}`, ""];
      for (const e of entries) {
        lines.push(`## v${e.version} — ${e.title} (${formatDateWIB(e.releaseDate)})`);
        if (e.summary) lines.push(e.summary);
        lines.push("");
        for (const sec of ["added", "improved", "fixed"] as SectionKey[]) {
          if (e.sections[sec]?.length > 0) {
            lines.push(`### ${SECTION_META[sec].label}`);
            for (const item of e.sections[sec]) lines.push(`- ${item}`);
            lines.push("");
          }
        }
      }
      await navigator.clipboard.writeText(lines.join("\n"));
      setCopiedMd(true);
      setTimeout(() => setCopiedMd(false), 1800);
    } catch {
      // ignore clipboard errors
    }
  };

  const handleOpenExternal = (url: string) => {
    const href = resolveExternalHref(url);
    openUrl(href).catch(() => window.open(href, "_blank"));
  };

  return (
    <div className="flex-1 w-full overflow-y-auto">
      <div className="p-6 md:p-8 max-w-6xl mx-auto w-full">
        <div className="flex flex-col lg:flex-row gap-8">
          {/* MAIN COLUMN */}
          <div className="flex-1 min-w-0">
            {/* Header */}
            <div className="flex flex-wrap items-start justify-between gap-4 mb-6">
              <div>
                <h2 className="text-2xl font-extrabold text-white flex items-center gap-2.5 tracking-tight">
                  <ScrollText className="w-6 h-6 text-sky-400" />
                  <span>Catatan Perubahan</span>
                </h2>
                <p className="text-xs text-slate-400 mt-1.5 leading-relaxed max-w-xl">
                  Lacak fitur baru, peningkatan, dan perbaikan di seluruh layanan Nismara Transport:
                  Website Transport, Bot Natasya, dan Nismara Companion.
                </p>
              </div>

              <div className="flex items-center gap-2">
                {entries.length > 0 && (
                  <button
                    type="button"
                    onClick={handleCopyMarkdown}
                    className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded-xl bg-slate-900 border border-slate-700/80 hover:border-slate-600 text-xs font-medium text-slate-300 hover:text-white transition-colors cursor-pointer"
                  >
                    {copiedMd ? (
                      <>
                        <Check className="w-3.5 h-3.5 text-emerald-400" />
                        <span className="text-emerald-400">Tersalin</span>
                      </>
                    ) : (
                      <>
                        <Copy className="w-3.5 h-3.5" />
                        <span>Salin MD</span>
                      </>
                    )}
                  </button>
                )}

                <button
                  type="button"
                  onClick={onRefresh}
                  disabled={loading}
                  className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded-xl bg-slate-900 border border-slate-700/80 hover:border-sky-500/50 text-xs font-semibold text-slate-200 hover:text-sky-300 transition-all cursor-pointer disabled:opacity-50"
                >
                  <RefreshCw className={`w-3.5 h-3.5 ${loading ? "animate-spin" : ""}`} />
                  <span>Refresh</span>
                </button>
              </div>
            </div>

            {/* 3 Product Underline Tabs */}
            <div
              role="tablist"
              className="flex items-center gap-6 border-b border-slate-800 overflow-x-auto mb-5"
            >
              {PRODUCT_TABS.map((prod) => {
                const isSelected = selectedProduct === prod.id;
                const count = (entriesByProduct[prod.id] || []).length;
                return (
                  <button
                    key={prod.id}
                    type="button"
                    role="tab"
                    aria-selected={isSelected}
                    onClick={() => setSelectedProduct(prod.id)}
                    className={`relative pb-3 text-xs sm:text-sm font-bold whitespace-nowrap transition-colors cursor-pointer flex items-center gap-2 ${
                      isSelected ? "text-white" : "text-slate-400 hover:text-slate-200"
                    }`}
                  >
                    <span>{prod.label}</span>
                    {count > 0 && (
                      <span
                        className={`text-[10px] px-1.5 py-0.5 rounded-md tabular-nums font-bold ${
                          isSelected
                            ? "bg-sky-500/20 text-sky-300 border border-sky-500/30"
                            : "bg-slate-800/90 text-slate-400"
                        }`}
                      >
                        {count}
                      </span>
                    )}
                    {isSelected && (
                      <span className="absolute left-0 right-0 bottom-0 h-0.5 bg-sky-400 rounded-full" />
                    )}
                  </button>
                );
              })}
            </div>

            {/* Notice Bar + Expand All */}
            <div className="flex flex-col sm:flex-row sm:items-center justify-between gap-3 mb-7">
              <div className="flex items-start sm:items-center gap-2 text-xs text-slate-400">
                <Info className="w-4 h-4 text-sky-400 shrink-0 mt-0.5 sm:mt-0" />
                <span>{activeMeta.notice}</span>
              </div>

              {allSectionKeys.length > 0 && (
                <button
                  type="button"
                  onClick={handleToggleAll}
                  className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded-xl bg-slate-900/90 border border-slate-800 hover:border-slate-700 text-xs font-medium text-slate-300 hover:text-white transition-colors shrink-0 self-start sm:self-auto cursor-pointer"
                >
                  {isAllExpanded ? (
                    <>
                      <ChevronsDownUp className="w-3.5 h-3.5" />
                      <span>Ciutkan semua</span>
                    </>
                  ) : (
                    <>
                      <ChevronsUpDown className="w-3.5 h-3.5" />
                      <span>Luaskan semua</span>
                    </>
                  )}
                </button>
              )}
            </div>

            {/* Loading / Empty / Timeline */}
            {loading && entries.length === 0 ? (
              <div className="space-y-4">
                {[1, 2].map((n) => (
                  <div
                    key={n}
                    className="rounded-2xl border border-slate-800 bg-slate-900/60 p-6 animate-pulse space-y-3"
                  >
                    <div className="h-4 w-32 bg-slate-800 rounded" />
                    <div className="h-5 w-2/3 bg-slate-800 rounded" />
                    <div className="h-3 w-full bg-slate-800/80 rounded" />
                  </div>
                ))}
              </div>
            ) : entries.length === 0 ? (
              <div className="rounded-2xl border border-slate-800 bg-slate-900/60 p-10 text-center space-y-2">
                <p className="text-sm font-bold text-slate-200">
                  Belum ada catatan perubahan untuk {activeMeta.label}
                </p>
                <p className="text-xs text-slate-400 max-w-md mx-auto">
                  Rilis terbaru yang diterbitkan di koleksi changelogs akan otomatis muncul di sini.
                </p>
              </div>
            ) : (
              <div className="space-y-8">
                {entries.map((entry, idx) => {
                  const anchorId = `cl-v${entry.version}`;
                  const isLatest = idx === 0;
                  const countSentence = buildCountSentence(entry.sections);
                  const availableSections = (["added", "improved", "fixed"] as SectionKey[]).filter(
                    (sec) => (entry.sections[sec] || []).length > 0
                  );

                  return (
                    <article
                      key={entry._id}
                      id={anchorId}
                      className="flex flex-col md:flex-row gap-4 md:gap-6 scroll-mt-4"
                    >
                      {/* Left Version + Date Column */}
                      <div className="md:w-36 shrink-0 md:pt-1">
                        <div className="flex md:flex-col items-center md:items-start gap-2.5 md:gap-1.5">
                          <div className="flex items-center gap-2">
                            <span className="text-sm font-extrabold text-white tabular-nums font-mono">
                              v{entry.version}
                            </span>
                            {isLatest && (
                              <span className="inline-flex items-center px-1.5 py-0.5 rounded-md bg-sky-500/15 border border-sky-500/35 text-[9px] font-black tracking-wider text-sky-300 uppercase">
                                TERBARU
                              </span>
                            )}
                          </div>
                          <time className="text-[11px] text-slate-400">
                            {formatDateWIB(entry.releaseDate)}
                          </time>
                        </div>
                      </div>

                      {/* Center Release Card */}
                      <div className="flex-1 min-w-0 rounded-2xl border border-slate-800/90 bg-slate-900/75 p-5 space-y-4 shadow-xl shadow-black/20">
                        <div className="space-y-2">
                          <h3 className="text-base sm:text-lg font-bold text-white leading-snug">
                            {entry.title}
                          </h3>
                          <p className="text-xs sm:text-[13px] text-slate-300 leading-relaxed">
                            {entry.summary}
                            {countSentence ? ` ${countSentence}` : ""}
                          </p>

                          {(entry.highlightFeatureUrl || entry.articleUrl) && (
                            <div className="flex flex-wrap items-center gap-3 pt-1">
                              {entry.highlightFeatureUrl && (
                                <button
                                  type="button"
                                  onClick={() => handleOpenExternal(entry.highlightFeatureUrl!)}
                                  className="inline-flex items-center gap-1 text-xs font-semibold text-sky-400 hover:text-sky-300 hover:underline cursor-pointer"
                                >
                                  <span>{entry.highlightFeatureLabel || "Lihat Fitur Terkait"}</span>
                                  <ArrowUpRight className="w-3.5 h-3.5" />
                                </button>
                              )}
                              {entry.articleUrl && (
                                <button
                                  type="button"
                                  onClick={() => handleOpenExternal(entry.articleUrl!)}
                                  className="inline-flex items-center gap-1 text-xs font-semibold text-slate-400 hover:text-white transition-colors cursor-pointer"
                                >
                                  <span>Baca artikel lengkap</span>
                                  <ExternalLink className="w-3.5 h-3.5" />
                                </button>
                              )}
                            </div>
                          )}
                        </div>

                        {/* Collapsible Accordions */}
                        {availableSections.length > 0 && (
                          <div className="space-y-2">
                            {availableSections.map((sec) => {
                              const items = entry.sections[sec];
                              const meta = SECTION_META[sec];
                              const key = `${entry._id}:${sec}`;
                              const isOpen = Boolean(openSections[key]);

                              return (
                                <div
                                  key={sec}
                                  className="rounded-xl border border-slate-800 bg-slate-950/60 overflow-hidden"
                                >
                                  <button
                                    type="button"
                                    onClick={() => handleToggleSection(entry._id, sec)}
                                    aria-expanded={isOpen}
                                    className="w-full flex items-center justify-between px-4 py-2.5 text-left hover:bg-slate-800/40 transition-colors cursor-pointer"
                                  >
                                    <span className="flex items-center gap-2 text-xs font-bold text-slate-100">
                                      <span className={`w-2 h-2 rounded-full ${meta.dotClass}`} />
                                      <span>{meta.label}</span>
                                      <span className="text-[11px] font-normal text-slate-400 tabular-nums">
                                        ({items.length})
                                      </span>
                                    </span>
                                    <ChevronDown
                                      className={`w-4 h-4 text-slate-400 transition-transform duration-200 ${
                                        isOpen ? "rotate-180" : ""
                                      }`}
                                    />
                                  </button>

                                  {isOpen && (
                                    <div className="px-4 pb-3.5 pt-1 border-t border-slate-800/80">
                                      <ul className="space-y-2 pt-2">
                                        {items.map((text, itemIdx) => (
                                          <li
                                            key={itemIdx}
                                            className="flex items-start gap-2.5 text-xs text-slate-300 leading-relaxed"
                                          >
                                            <span className="mt-1.5 w-1.5 h-1.5 rounded-full bg-slate-500 shrink-0" />
                                            <span>{text}</span>
                                          </li>
                                        ))}
                                      </ul>
                                    </div>
                                  )}
                                </div>
                              );
                            })}
                          </div>
                        )}
                      </div>
                    </article>
                  );
                })}
              </div>
            )}
          </div>

          {/* RIGHT STICKY VERSION ANCHOR */}
          {entries.length > 0 && (
            <aside className="hidden lg:block w-40 shrink-0">
              <div className="sticky top-6">
                <p className="text-[11px] font-bold uppercase tracking-wider text-slate-400 mb-2.5">
                  Di halaman ini
                </p>
                <nav className="border-l border-slate-800 space-y-0.5 max-h-[calc(100vh-140px)] overflow-y-auto pr-1">
                  {entries.map((entry) => {
                    const anchorId = `cl-v${entry.version}`;
                    const isCurrent = activeAnchor === anchorId;
                    return (
                      <button
                        key={entry._id}
                        type="button"
                        onClick={() => handleJump(anchorId)}
                        className={`block w-full text-left pl-3 py-1.5 -ml-px border-l-2 text-xs font-mono transition-colors tabular-nums cursor-pointer ${
                          isCurrent
                            ? "border-sky-400 text-sky-300 font-bold"
                            : "border-transparent text-slate-400 hover:text-white hover:border-slate-600"
                        }`}
                      >
                        v{entry.version}
                      </button>
                    );
                  })}
                </nav>
              </div>
            </aside>
          )}
        </div>
      </div>
    </div>
  );
}
