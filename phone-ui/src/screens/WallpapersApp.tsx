import React, { useEffect, useState } from 'react';
import {
  Check,
  ChevronLeft,
  ClipboardPaste,
  Download,
  Image as ImageIcon,
  Palette,
  Smartphone,
  Trash2,
} from 'lucide-react';
import { TelemetryData } from '../types/telemetry';

interface Props {
  telemetry: TelemetryData;
  lockSpec: string;
  homeSpec: string;
  onSelectWallpaper: (target: 'both' | 'lock' | 'home', spec: string) => void;
  frameColor?: number;
  onBack: () => void;
}

export const WallpapersApp: React.FC<Props> = ({
  telemetry,
  lockSpec,
  homeSpec,
  onSelectWallpaper,
  frameColor = 0,
  onBack,
}) => {
  const [tab, setTab] = useState<'wallpaper' | 'frame'>('wallpaper');
  const [target, setTarget] = useState<'both' | 'lock' | 'home'>('both');
  const [selectedFrame, setSelectedFrame] = useState<number>(frameColor);
  const [urlInput, setUrlInput] = useState<string>('');
  const [localFeedback, setLocalFeedback] = useState<string>('');

  useEffect(() => {
    setSelectedFrame(frameColor);
  }, [frameColor]);

  // Listen for Windows clipboard text pushed from C++ bridge when user taps "Tempel"
  useEffect(() => {
    const handler = (text: string) => {
      const cleaned = String(text || '').trim();
      if (cleaned) {
        setUrlInput(cleaned);
        setLocalFeedback('');
      } else {
        setLocalFeedback('Clipboard kosong. Salin tautan gambar terlebih dulu.');
      }
    };
    window.nismara?.on?.('clipboard', handler);
  }, []);

  const themes = [
    {
      id: 'ultramarine',
      name: 'Nismara Ultramarine',
      desc: 'Biru tua dengan aksen biru muda',
      grad: 'linear-gradient(135deg, #2563eb 0%, #1e1b4b 55%, #020617 100%)',
    },
    {
      id: 'midnight',
      name: 'Midnight Titanium',
      desc: 'Abu gelap bergaya karbon',
      grad: 'linear-gradient(135deg, #334155 0%, #0f172a 55%, #000000 100%)',
    },
    {
      id: 'executive',
      name: 'Executive Gold',
      desc: 'Kuning emas dengan latar gelap',
      grad: 'linear-gradient(135deg, #d97706 0%, #292524 55%, #000000 100%)',
    },
    {
      id: 'cyberpunk',
      name: 'Cyberpunk Neon',
      desc: 'Ungu tua dengan sentuhan neon',
      grad: 'linear-gradient(135deg, #c026d3 0%, #3b0764 55%, #020617 100%)',
    },
    {
      id: 'sunset',
      name: 'Sunset Horizon',
      desc: 'Merah senja dan tembaga hangat',
      grad: 'linear-gradient(135deg, #e11d48 0%, #7c2d12 55%, #020617 100%)',
    },
  ];

  const frameColors = [
    { idx: 0, name: 'Ultramarine', desc: 'Biru tua metalik', swatch: '#5d6cf0', border: '#818cf8' },
    { idx: 1, name: 'Black Titanium', desc: 'Hitam dop gelap', swatch: '#272a30', border: '#64748b' },
    { idx: 2, name: 'Natural Titanium', desc: 'Perak abu metalik', swatch: '#9ca3af', border: '#cbd5e1' },
    { idx: 3, name: 'Teal', desc: 'Hijau toska metalik', swatch: '#2dd4bf', border: '#5eead4' },
    { idx: 4, name: 'Rose Pink', desc: 'Merah muda lembut', swatch: '#f472b6', border: '#f9a8d4' },
  ];

  const customWallpapers = telemetry.custom_wallpapers || [];
  const isDownloading = Boolean(telemetry.wallpaper_downloading);
  const statusMsg = localFeedback || telemetry.wallpaper_status_message || '';
  const activeSpec = target === 'home' ? homeSpec : lockSpec;

  const isSpecActive = (spec: string) => {
    if (target === 'both') {
      return lockSpec === spec && homeSpec === spec;
    }
    return activeSpec === spec;
  };

  const handleSelectFrame = (idx: number) => {
    setSelectedFrame(idx);
    window.nismara?.setFrameColor?.(idx);
  };

  const handlePaste = () => {
    setLocalFeedback('');
    if (window.nismara?.requestClipboardText) {
      window.nismara.requestClipboardText();
    } else if (navigator.clipboard?.readText) {
      navigator.clipboard.readText().then((t) => setUrlInput(t.trim())).catch(() => {});
    }
  };

  const handleDownload = () => {
    const clean = urlInput.trim();
    if (!clean) {
      setLocalFeedback('Tempel tautan gambar terlebih dulu.');
      return;
    }
    if (!clean.startsWith('https://')) {
      setLocalFeedback('Gunakan tautan gambar yang diawali https://');
      return;
    }
    setLocalFeedback('');
    window.nismara?.downloadWallpaperUrl?.(clean, target);
  };

  const handleDeleteCustom = (e: React.MouseEvent, filename: string) => {
    e.stopPropagation();
    window.nismara?.deleteCustomWallpaper?.(filename);
  };

  return (
    <div
      style={{
        width: 350,
        height: 758,
        paddingTop: 52,
        paddingBottom: 28,
        paddingLeft: 16,
        paddingRight: 16,
        display: 'flex',
        flexDirection: 'column',
        boxSizing: 'border-box',
        backgroundColor: 'var(--surface-app)',
        color: 'var(--text-primary)',
        fontFamily: 'var(--font-sans)',
        userSelect: 'none',
      }}
    >
      {/* Header */}
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          paddingBottom: 10,
          borderBottom: '1px solid var(--border-subtle)',
        }}
      >
        <button
          onClick={onBack}
          style={{
            display: 'flex',
            alignItems: 'center',
            gap: 2,
            fontSize: 12,
            fontWeight: 600,
            color: '#38bdf8',
            background: 'none',
            border: 'none',
            cursor: 'pointer',
            padding: 0,
          }}
        >
          <ChevronLeft size={15} />
          <span>Beranda</span>
        </button>
        <span style={{ fontSize: 13.5, fontWeight: 700, color: '#ffffff' }}>
          Tema &amp; Tampilan
        </span>
        <span style={{ width: 48 }} />
      </div>

      {/* Segmented Control */}
      <div
        style={{
          display: 'flex',
          gap: 6,
          padding: 4,
          marginTop: 10,
          marginBottom: 10,
          borderRadius: 12,
          backgroundColor: 'rgba(15, 23, 42, 0.85)',
          border: '1px solid rgba(255, 255, 255, 0.08)',
        }}
      >
        <button
          onClick={() => setTab('wallpaper')}
          style={{
            flex: 1,
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'center',
            gap: 6,
            padding: '7px 8px',
            borderRadius: 9,
            border: 'none',
            cursor: 'pointer',
            fontSize: 11.5,
            fontWeight: 700,
            color: tab === 'wallpaper' ? '#ffffff' : '#94a3b8',
            backgroundColor: tab === 'wallpaper' ? 'rgba(56, 189, 248, 0.22)' : 'transparent',
          }}
        >
          <Palette size={13} />
          <span>Wallpaper</span>
        </button>
        <button
          onClick={() => setTab('frame')}
          style={{
            flex: 1,
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'center',
            gap: 6,
            padding: '7px 8px',
            borderRadius: 9,
            border: 'none',
            cursor: 'pointer',
            fontSize: 11.5,
            fontWeight: 700,
            color: tab === 'frame' ? '#ffffff' : '#94a3b8',
            backgroundColor: tab === 'frame' ? 'rgba(56, 189, 248, 0.22)' : 'transparent',
          }}
        >
          <Smartphone size={13} />
          <span>Warna Bingkai</span>
        </button>
      </div>

      <div data-scroll-container="true" className="scroll-area">
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10, paddingBottom: 24 }}>
          {tab === 'wallpaper' ? (
            <>
              {/* Target Selector: Semua / Layar Kunci / Beranda */}
              <div
                style={{
                  display: 'grid',
                  gridTemplateColumns: '1fr 1fr 1fr',
                  gap: 4,
                  padding: 3,
                  borderRadius: 10,
                  backgroundColor: 'rgba(15, 23, 42, 0.75)',
                  border: '1px solid rgba(255, 255, 255, 0.07)',
                }}
              >
                {(
                  [
                    { id: 'both', label: 'Semua' },
                    { id: 'lock', label: 'Layar Kunci' },
                    { id: 'home', label: 'Beranda' },
                  ] as const
                ).map((t) => (
                  <button
                    key={t.id}
                    onClick={() => setTarget(t.id)}
                    style={{
                      padding: '5px 4px',
                      borderRadius: 7,
                      border: 'none',
                      cursor: 'pointer',
                      fontSize: 10.5,
                      fontWeight: 700,
                      color: target === t.id ? '#020617' : '#94a3b8',
                      backgroundColor: target === t.id ? '#38bdf8' : 'transparent',
                    }}
                  >
                    {t.label}
                  </button>
                ))}
              </div>

              {/* Download Wallpaper from Image URL */}
              <div
                style={{
                  backgroundColor: 'var(--surface-card)',
                  borderRadius: 14,
                  border: '1px solid var(--border-subtle)',
                  padding: '10px 11px',
                  display: 'flex',
                  flexDirection: 'column',
                  gap: 8,
                }}
              >
                <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                  <span style={{ fontSize: 11, fontWeight: 700, color: '#e2e8f0' }}>
                    Pasang dari Tautan Gambar
                  </span>
                  <button
                    onClick={handlePaste}
                    style={{
                      display: 'inline-flex',
                      alignItems: 'center',
                      gap: 4,
                      fontSize: 10,
                      fontWeight: 700,
                      color: '#38bdf8',
                      backgroundColor: 'rgba(56, 189, 248, 0.14)',
                      border: '1px solid rgba(56, 189, 248, 0.3)',
                      borderRadius: 7,
                      padding: '3px 7px',
                      cursor: 'pointer',
                    }}
                  >
                    <ClipboardPaste size={11} />
                    <span>Tempel</span>
                  </button>
                </div>

                <input
                  type="text"
                  value={urlInput}
                  onChange={(e) => setUrlInput(e.target.value)}
                  placeholder="https://... (PNG, JPG, WebP)"
                  style={{
                    width: '100%',
                    boxSizing: 'border-box',
                    backgroundColor: 'rgba(2, 6, 23, 0.7)',
                    border: '1px solid rgba(148, 163, 184, 0.25)',
                    borderRadius: 9,
                    padding: '7px 9px',
                    color: '#f8fafc',
                    fontSize: 11,
                    outline: 'none',
                  }}
                />

                <button
                  onClick={handleDownload}
                  disabled={isDownloading}
                  style={{
                    display: 'flex',
                    alignItems: 'center',
                    justifyContent: 'center',
                    gap: 6,
                    width: '100%',
                    padding: '8px 10px',
                    borderRadius: 9,
                    border: 'none',
                    backgroundColor: isDownloading ? '#334155' : '#0ea5e9',
                    color: isDownloading ? '#cbd5e1' : '#020617',
                    fontSize: 11.5,
                    fontWeight: 800,
                    cursor: isDownloading ? 'default' : 'pointer',
                  }}
                >
                  <Download size={13} />
                  <span>{isDownloading ? 'Mengunduh gambar...' : 'Unduh & Pasang'}</span>
                </button>

                {statusMsg && (
                  <div
                    style={{
                      fontSize: 10.5,
                      lineHeight: 1.35,
                      color: statusMsg.toLowerCase().includes('berhasil') ? '#34d399' : '#fbbf24',
                      paddingTop: 1,
                    }}
                  >
                    {statusMsg}
                  </div>
                )}

                <div style={{ fontSize: 10, color: '#94a3b8', lineHeight: 1.35 }}>
                  Gambar tersimpan otomatis di PC. Foto lokal &amp; screenshot game juga bisa ditambahkan dari Nismara Companion.
                </div>
              </div>

              {/* Saved Custom Wallpapers Grid */}
              {customWallpapers.length > 0 && (
                <div style={{ display: 'flex', flexDirection: 'column', gap: 6 }}>
                  <div style={{ display: 'flex', alignItems: 'center', gap: 6, paddingLeft: 2 }}>
                    <ImageIcon size={12} style={{ color: '#38bdf8' }} />
                    <span style={{ fontSize: 10.5, fontWeight: 800, color: '#94a3b8', letterSpacing: '0.04em' }}>
                      KOLEKSI FOTO SAYA ({customWallpapers.length})
                    </span>
                  </div>
                  <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
                    {customWallpapers.map((fname) => {
                      const active = isSpecActive(fname);
                      return (
                        <div
                          key={fname}
                          onClick={() => onSelectWallpaper(target, fname)}
                          style={{
                            position: 'relative',
                            height: 104,
                            borderRadius: 12,
                            overflow: 'hidden',
                            cursor: 'pointer',
                            border: active
                              ? '2px solid #38bdf8'
                              : '1px solid rgba(255, 255, 255, 0.12)',
                            backgroundImage: `url("file:///wallpapers/${encodeURIComponent(fname)}")`,
                            backgroundSize: 'cover',
                            backgroundPosition: 'center',
                            backgroundColor: '#0f172a',
                          }}
                        >
                          {active && (
                            <div
                              style={{
                                position: 'absolute',
                                top: 6,
                                left: 6,
                                width: 20,
                                height: 20,
                                borderRadius: 10,
                                backgroundColor: '#38bdf8',
                                color: '#020617',
                                display: 'flex',
                                alignItems: 'center',
                                justifyContent: 'center',
                              }}
                            >
                              <Check size={12} strokeWidth={3} />
                            </div>
                          )}
                          <button
                            onClick={(e) => handleDeleteCustom(e, fname)}
                            aria-label="Hapus wallpaper"
                            style={{
                              position: 'absolute',
                              top: 6,
                              right: 6,
                              width: 22,
                              height: 22,
                              borderRadius: 7,
                              border: 'none',
                              backgroundColor: 'rgba(15, 23, 42, 0.78)',
                              color: '#fca5a5',
                              display: 'flex',
                              alignItems: 'center',
                              justifyContent: 'center',
                              cursor: 'pointer',
                            }}
                          >
                            <Trash2 size={11} />
                          </button>
                        </div>
                      );
                    })}
                  </div>
                </div>
              )}

              {/* Built-in Theme Presets */}
              <div style={{ display: 'flex', flexDirection: 'column', gap: 7 }}>
                <span style={{ fontSize: 10.5, fontWeight: 800, color: '#94a3b8', letterSpacing: '0.04em', paddingLeft: 2 }}>
                  TEMA BAWAAN
                </span>
                {themes.map((t) => {
                  const spec = `preset:${t.id}`;
                  const active = isSpecActive(spec);
                  return (
                    <button
                      key={t.id}
                      onClick={() => onSelectWallpaper(target, spec)}
                      style={{
                        display: 'flex',
                        alignItems: 'center',
                        gap: 12,
                        width: '100%',
                        padding: '9px 11px',
                        borderRadius: 13,
                        backgroundColor: active ? 'rgba(56, 189, 248, 0.14)' : 'var(--surface-card)',
                        border: active
                          ? '1px solid rgba(56, 189, 248, 0.55)'
                          : '1px solid var(--border-subtle)',
                        cursor: 'pointer',
                        textAlign: 'left',
                      }}
                    >
                      <div
                        style={{
                          width: 34,
                          height: 46,
                          borderRadius: 8,
                          background: t.grad,
                          border: '1px solid rgba(255, 255, 255, 0.2)',
                          flexShrink: 0,
                        }}
                      />
                      <div style={{ flex: 1 }}>
                        <div style={{ fontSize: 12, fontWeight: 700, color: '#f8fafc' }}>{t.name}</div>
                        <div style={{ fontSize: 10.5, color: '#94a3b8', marginTop: 2 }}>{t.desc}</div>
                      </div>
                      {active && (
                        <div
                          style={{
                            width: 22,
                            height: 22,
                            borderRadius: 11,
                            backgroundColor: '#38bdf8',
                            color: '#020617',
                            display: 'flex',
                            alignItems: 'center',
                            justifyContent: 'center',
                            flexShrink: 0,
                          }}
                        >
                          <Check size={13} strokeWidth={3} />
                        </div>
                      )}
                    </button>
                  );
                })}
              </div>
            </>
          ) : (
            <>
              <div style={{ fontSize: 11, color: '#94a3b8', marginBottom: 2 }}>
                Pilih warna rangka fisik Companion Phone:
              </div>
              {frameColors.map((fc) => {
                const active = selectedFrame === fc.idx;
                return (
                  <button
                    key={fc.idx}
                    onClick={() => handleSelectFrame(fc.idx)}
                    style={{
                      display: 'flex',
                      alignItems: 'center',
                      gap: 12,
                      width: '100%',
                      padding: '11px 12px',
                      borderRadius: 14,
                      backgroundColor: active ? 'rgba(56, 189, 248, 0.14)' : 'var(--surface-card)',
                      border: active
                        ? '1px solid rgba(56, 189, 248, 0.55)'
                        : '1px solid var(--border-subtle)',
                      cursor: 'pointer',
                      textAlign: 'left',
                    }}
                  >
                    <div
                      style={{
                        width: 34,
                        height: 34,
                        borderRadius: 17,
                        backgroundColor: fc.swatch,
                        border: `2px solid ${fc.border}`,
                        flexShrink: 0,
                      }}
                    />
                    <div style={{ flex: 1 }}>
                      <div style={{ fontSize: 12.5, fontWeight: 700, color: '#f8fafc' }}>{fc.name}</div>
                      <div style={{ fontSize: 10.5, color: '#94a3b8', marginTop: 2 }}>{fc.desc}</div>
                    </div>
                    {active && (
                      <div
                        style={{
                          width: 22,
                          height: 22,
                          borderRadius: 11,
                          backgroundColor: '#38bdf8',
                          color: '#020617',
                          display: 'flex',
                          alignItems: 'center',
                          justifyContent: 'center',
                          flexShrink: 0,
                        }}
                      >
                        <Check size={13} strokeWidth={3} />
                      </div>
                    )}
                  </button>
                );
              })}
            </>
          )}
        </div>
      </div>
    </div>
  );
};
