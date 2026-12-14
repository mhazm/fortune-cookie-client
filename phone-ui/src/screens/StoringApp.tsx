import React, { useEffect, useMemo, useState } from 'react';
import {
  StoringOrder,
  StoringSaveSlot,
  TelemetryData,
} from '../types/telemetry';
import {
  Wrench,
  RefreshCw,
  MapPin,
  ArrowRight,
  Truck,
  Package,
  CheckCircle2,
  AlertTriangle,
  Link2,
  Send,
  RotateCcw,
  Star,
  Clock,
  ShieldCheck,
  Navigation,
} from 'lucide-react';

interface Props {
  telemetry: TelemetryData;
  onBack: () => void;
  onStoringCommand: (command: Record<string, unknown>) => void;
}

type StoringTab = 'active' | 'board' | 'summary';
type MarketMode = 'freight_market' | 'cargo_market';

const QUICK_NOTES = [
  'Sedang muat barang di lokasi awal',
  'Baru berangkat menuju kota tujuan',
  'Istirahat sebentar di rest area',
  'Sebentar lagi tiba di lokasi tujuan',
];

function formatNumber(n: number): string {
  return Math.round(n || 0).toLocaleString('id-ID');
}

function formatModeLabel(mode: string): string {
  return mode === 'storing_towing' ? 'Derek Towing' : 'Antar Sparepart';
}

function formatStatusLabel(status: string): { text: string; color: string; bg: string } {
  switch (status) {
    case 'storing_claimed':
      return { text: 'Siap Berangkat', color: '#fbbf24', bg: 'rgba(245, 158, 11, 0.16)' };
    case 'storing_in_transit':
      return { text: 'Dalam Perjalanan', color: '#38bdf8', bg: 'rgba(56, 189, 248, 0.16)' };
    case 'ready_to_service':
      return { text: 'Siap Servis', color: '#34d399', bg: 'rgba(52, 211, 153, 0.18)' };
    default:
      return { text: 'Terbuka', color: '#a78bfa', bg: 'rgba(167, 139, 250, 0.16)' };
  }
}

function formatTierLabel(tier?: string): string {
  switch (tier) {
    case 'head':
      return 'Kepala Divisi Storing';
    case 'staff':
      return 'Staf Storing Unit';
    case 'member':
      return 'Kru Storing Unit';
    default:
      return 'Anggota Storing';
  }
}

function formatRelativeSaveTime(ms: number): string {
  if (!ms) return '';
  const diffMin = Math.max(0, Math.round((Date.now() - ms) / 60000));
  if (diffMin < 1) return 'Baru saja';
  if (diffMin < 60) return `${diffMin} mnt lalu`;
  const hrs = Math.round(diffMin / 60);
  if (hrs < 24) return `${hrs} jam lalu`;
  return `${Math.round(hrs / 24)} hari lalu`;
}

export const StoringApp: React.FC<Props> = ({ telemetry, onBack, onStoringCommand }) => {
  const st = telemetry.storing_state;
  const activeOrder: StoringOrder | null = st?.activeOrder ?? null;
  const openOrders: StoringOrder[] = st?.openOrders ?? [];
  const matchingJob = st?.matchingJob ?? null;
  const saveSlots: StoringSaveSlot[] = st?.saveSlots ?? [];
  const stats = st?.stats ?? { completedDeliveries: 0, totalEarnings: 0, avgRating: null };
  const busy = Boolean(st?.busy);
  const lastResult = st?.lastActionResult ?? null;
  const isOnCooldown = Boolean(st?.access?.isOnCooldown);
  const tier = st?.access?.tier || telemetry.storing_tier || 'member';

  const [tab, setTab] = useState<StoringTab>(() =>
    telemetry.storing_has_active || activeOrder ? 'active' : 'board'
  );
  const [boardFilter, setBoardFilter] = useState<'all' | 'storing_parts' | 'storing_towing'>('all');
  const [marketMode, setMarketMode] = useState<MarketMode>('freight_market');
  const [selectedSavePath, setSelectedSavePath] = useState<string>('');
  const [confirmClaimId, setConfirmClaimId] = useState<string | null>(null);
  const [confirmArrival, setConfirmArrival] = useState(false);
  const [confirmStartService, setConfirmStartService] = useState(false);
  const [dismissedSeq, setDismissedSeq] = useState<number>(0);

  // Trigger initial refresh when opened, then light periodic refresh while open
  useEffect(() => {
    onStoringCommand({ action: 'refresh' });
    const timer = setInterval(() => {
      onStoringCommand({ action: 'refresh' });
    }, 25000);
    return () => clearInterval(timer);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  // Auto-pick newest save slot when slots arrive
  useEffect(() => {
    if (saveSlots.length === 0) return;
    const stillValid = saveSlots.some((s) => s.path === selectedSavePath);
    if (!stillValid) {
      setSelectedSavePath(saveSlots[0].path);
    }
  }, [saveSlots, selectedSavePath]);

  // Switch automatically to Misi Aktif right after claiming a task
  useEffect(() => {
    if (lastResult?.ok && lastResult.action === 'claim' && activeOrder) {
      setTab('active');
      setConfirmClaimId(null);
    }
  }, [lastResult, activeOrder]);

  const selectedSlot = useMemo(
    () => saveSlots.find((s) => s.path === selectedSavePath) || saveSlots[0] || null,
    [saveSlots, selectedSavePath]
  );

  const filteredOrders = useMemo(() => {
    if (boardFilter === 'all') return openOrders;
    return openOrders.filter((o) => o.serviceMode === boardFilter);
  }, [openOrders, boardFilter]);

  const showToast = Boolean(
    lastResult &&
      lastResult.message &&
      lastResult.seq !== dismissedSeq
  );

  const cardStyle: React.CSSProperties = {
    backgroundColor: 'rgba(20, 30, 52, 0.78)',
    borderRadius: 14,
    border: '1px solid rgba(255,255,255,0.09)',
    padding: '11px 12px',
    display: 'flex',
    flexDirection: 'column',
    gap: 8,
  };

  const labelStyle: React.CSSProperties = {
    fontSize: 10,
    fontWeight: 700,
    color: '#94a3b8',
    letterSpacing: '0.04em',
    textTransform: 'uppercase',
  };

  const pillBtn = (active: boolean): React.CSSProperties => ({
    flex: 1,
    border: active ? '1px solid rgba(251, 146, 60, 0.65)' : '1px solid rgba(255,255,255,0.08)',
    backgroundColor: active ? 'rgba(249, 115, 22, 0.22)' : 'rgba(15, 23, 42, 0.65)',
    color: active ? '#fdba74' : '#94a3b8',
    borderRadius: 9,
    padding: '6px 6px',
    fontSize: 10.5,
    fontWeight: 700,
    cursor: 'pointer',
    textAlign: 'center',
  });

  const handleRefresh = () => {
    onStoringCommand({ action: 'refresh' });
  };

  const handleClaim = (orderId: string) => {
    setConfirmClaimId(null);
    onStoringCommand({ action: 'claim', orderId });
  };

  const handleDispatchSave = () => {
    if (!activeOrder || !selectedSlot) return;
    onStoringCommand({
      action: 'dispatch_save',
      orderId: activeOrder.id,
      savePath: selectedSlot.path,
      marketMode,
    });
  };

  const handleRestoreBackup = () => {
    if (!selectedSlot) return;
    onStoringCommand({
      action: 'restore_backup',
      savePath: selectedSlot.path,
    });
  };

  const handleLinkJob = (jobId: string) => {
    if (!activeOrder || !jobId) return;
    onStoringCommand({
      action: 'link_job',
      orderId: activeOrder.id,
      jobId,
    });
  };

  const handleQuickNote = (message: string) => {
    if (!activeOrder) return;
    onStoringCommand({
      action: 'send_note',
      orderId: activeOrder.id,
      message,
      currentCity: telemetry.city_src || '',
    });
  };

  const handleConfirmArrival = () => {
    if (!activeOrder) return;
    setConfirmArrival(false);
    onStoringCommand({
      action: 'confirm_arrival',
      orderId: activeOrder.id,
    });
  };

  const handleStartService = () => {
    if (!activeOrder) return;
    setConfirmStartService(false);
    onStoringCommand({
      action: 'start_service',
      orderId: activeOrder.id,
    });
  };

  // Determine detected linkable job (either server matchingJob or live telemetry job)
  const linkableJobId = matchingJob?.jobId || (telemetry.job_active ? telemetry.active_job_db_id || '' : '');
  const isJobCompleted = matchingJob?.status === 'COMPLETED';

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
        gap: 10,
        boxSizing: 'border-box',
        backgroundColor: 'var(--surface-app)',
        color: 'var(--text-primary)',
        userSelect: 'none',
      }}
    >
      {/* Header */}
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          paddingBottom: 8,
          borderBottom: '1px solid var(--border-subtle)',
        }}
      >
        <button
          onClick={onBack}
          style={{
            fontSize: 12,
            fontWeight: 600,
            color: '#38bdf8',
            background: 'none',
            border: 'none',
            cursor: 'pointer',
            padding: '4px 0',
          }}
        >
          ‹ Beranda
        </button>
        <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
          <Wrench size={14} color="#fb923c" />
          <span style={{ fontSize: 13.5, fontWeight: 700, color: '#ffffff' }}>Storing Unit</span>
        </div>
        <button
          onClick={handleRefresh}
          disabled={busy}
          title="Muat ulang data Storing"
          style={{
            background: 'rgba(255,255,255,0.06)',
            border: '1px solid rgba(255,255,255,0.1)',
            borderRadius: 8,
            padding: '4px 7px',
            color: '#e2e8f0',
            cursor: busy ? 'wait' : 'pointer',
            display: 'flex',
            alignItems: 'center',
            gap: 4,
            fontSize: 10.5,
            fontWeight: 600,
            opacity: busy ? 0.6 : 1,
          }}
        >
          <RefreshCw size={12} />
        </button>
      </div>

      {/* 3-Tab Switcher */}
      <div style={{ display: 'flex', gap: 6 }}>
        <button onClick={() => setTab('active')} style={pillBtn(tab === 'active')}>
          Misi Aktif{activeOrder ? ' • 1' : ''}
        </button>
        <button onClick={() => setTab('board')} style={pillBtn(tab === 'board')}>
          Papan SPK{openOrders.length > 0 ? ` (${openOrders.length})` : ''}
        </button>
        <button onClick={() => setTab('summary')} style={pillBtn(tab === 'summary')}>
          Ringkasan
        </button>
      </div>

      {/* Scrollable Body (aturan scroll-area wajib untuk 350x758) */}
      <div data-scroll-container="true" className="scroll-area" style={{ flex: 1, minHeight: 0 }}>
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10, paddingBottom: 24 }}>
          {/* Action Result Toast */}
          {showToast && lastResult && (
            <div
              onClick={() => setDismissedSeq(lastResult.seq)}
              style={{
                borderRadius: 12,
                padding: '9px 11px',
                fontSize: 11,
                lineHeight: 1.4,
                cursor: 'pointer',
                display: 'flex',
                alignItems: 'flex-start',
                gap: 8,
                backgroundColor: lastResult.ok
                  ? 'rgba(16, 185, 129, 0.16)'
                  : 'rgba(239, 68, 68, 0.16)',
                border: lastResult.ok
                  ? '1px solid rgba(52, 211, 153, 0.4)'
                  : '1px solid rgba(248, 113, 113, 0.4)',
                color: lastResult.ok ? '#a7f3d0' : '#fecaca',
              }}
            >
              {lastResult.ok ? (
                <CheckCircle2 size={15} style={{ flexShrink: 0, marginTop: 1 }} />
              ) : (
                <AlertTriangle size={15} style={{ flexShrink: 0, marginTop: 1 }} />
              )}
              <div style={{ flex: 1 }}>
                <div>{lastResult.message}</div>
                <div style={{ fontSize: 9.5, opacity: 0.7, marginTop: 3 }}>Ketuk untuk tutup</div>
              </div>
            </div>
          )}

          {/* TAB 1: MISI AKTIF */}
          {tab === 'active' && (
            <>
              {!activeOrder ? (
                <div style={{ ...cardStyle, alignItems: 'center', textAlign: 'center', padding: '22px 14px' }}>
                  <Truck size={28} color="#64748b" />
                  <div style={{ fontSize: 13, fontWeight: 700, color: '#f8fafc' }}>
                    Belum Ada Misi Aktif
                  </div>
                  <div style={{ fontSize: 11, color: '#94a3b8', lineHeight: 1.45 }}>
                    Ambil pesanan dari Papan SPK untuk mulai mengirim suku cadang atau menarik armada mogok.
                  </div>
                  <button
                    onClick={() => setTab('board')}
                    style={{
                      marginTop: 4,
                      background: 'linear-gradient(135deg, #f97316 0%, #ea580c 100%)',
                      color: '#ffffff',
                      border: 'none',
                      borderRadius: 10,
                      padding: '8px 16px',
                      fontSize: 11.5,
                      fontWeight: 700,
                      cursor: 'pointer',
                    }}
                  >
                    Lihat Papan SPK ({openOrders.length})
                  </button>
                </div>
              ) : (
                <>
                  {/* Active SPK Header Card */}
                  <div style={cardStyle}>
                    <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 6 }}>
                      <span style={{ fontSize: 12.5, fontWeight: 800, color: '#fdba74' }}>
                        {activeOrder.spkNumber}
                      </span>
                      <span
                        style={{
                          fontSize: 9.5,
                          fontWeight: 800,
                          padding: '2px 7px',
                          borderRadius: 99,
                          color: formatStatusLabel(activeOrder.status).color,
                          backgroundColor: formatStatusLabel(activeOrder.status).bg,
                        }}
                      >
                        {formatStatusLabel(activeOrder.status).text}
                      </span>
                    </div>

                    {/* Route Row */}
                    <div
                      style={{
                        display: 'flex',
                        alignItems: 'center',
                        gap: 6,
                        backgroundColor: 'rgba(2, 6, 23, 0.55)',
                        borderRadius: 10,
                        padding: '8px 10px',
                      }}
                    >
                      <MapPin size={14} color="#38bdf8" style={{ flexShrink: 0 }} />
                      <span style={{ fontSize: 12.5, fontWeight: 700, color: '#ffffff' }}>
                        {activeOrder.dispatchFromCity}
                      </span>
                      <ArrowRight size={13} color="#64748b" style={{ flexShrink: 0 }} />
                      <span style={{ fontSize: 12.5, fontWeight: 700, color: '#34d399' }}>
                        {activeOrder.dispatchToCity}
                      </span>
                    </div>

                    {/* Metadata Grid */}
                    <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 6, fontSize: 11 }}>
                      <div style={{ backgroundColor: 'rgba(15, 23, 42, 0.55)', borderRadius: 8, padding: '6px 8px' }}>
                        <div style={{ fontSize: 9.5, color: '#94a3b8' }}>Layanan &amp; Jarak</div>
                        <div style={{ fontWeight: 700, color: '#e2e8f0', marginTop: 2 }}>
                          {formatModeLabel(activeOrder.serviceMode)} ({formatNumber(activeOrder.estimatedDistanceKm)} km)
                        </div>
                      </div>
                      <div style={{ backgroundColor: 'rgba(15, 23, 42, 0.55)', borderRadius: 8, padding: '6px 8px' }}>
                        <div style={{ fontSize: 9.5, color: '#facc15' }}>Upah Kru</div>
                        <div style={{ fontWeight: 800, color: '#facc15', marginTop: 2 }}>
                          +{formatNumber(activeOrder.crewPayoutAmount)} NC
                        </div>
                      </div>
                    </div>

                    <div style={{ fontSize: 11, color: '#cbd5e1', display: 'flex', justifyContent: 'space-between' }}>
                      <span>
                        Armada: <strong>{activeOrder.fleetNumber}</strong> ({activeOrder.fleetName})
                      </span>
                    </div>
                    <div style={{ fontSize: 10.5, color: '#94a3b8' }}>
                      Pemilik: {activeOrder.ownerName}
                      {activeOrder.isSelfStoring ? ' (Armada sendiri)' : ''}
                    </div>
                  </div>

                  {/* STEP A: Job Dispatcher (hanya saat status storing_claimed) */}
                  {activeOrder.status === 'storing_claimed' && (
                    <div style={cardStyle}>
                      <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                        <span style={labelStyle}>Buat Pekerjaan di Game</span>
                        <span style={{ fontSize: 9.5, color: '#34d399', fontWeight: 700 }}>
                          Cadangan Otomatis
                        </span>
                      </div>

                      {/* Market Mode Toggle */}
                      <div style={{ display: 'flex', gap: 6 }}>
                        <button
                          onClick={() => setMarketMode('freight_market')}
                          style={{
                            flex: 1,
                            borderRadius: 9,
                            padding: '7px 6px',
                            fontSize: 10.5,
                            fontWeight: 700,
                            cursor: 'pointer',
                            border:
                              marketMode === 'freight_market'
                                ? '1px solid rgba(56, 189, 248, 0.7)'
                                : '1px solid rgba(255,255,255,0.1)',
                            backgroundColor:
                              marketMode === 'freight_market'
                                ? 'rgba(56, 189, 248, 0.18)'
                                : 'rgba(2, 6, 23, 0.55)',
                            color: marketMode === 'freight_market' ? '#7dd3fc' : '#94a3b8',
                          }}
                        >
                          Pasar Angkutan
                        </button>
                        <button
                          onClick={() => setMarketMode('cargo_market')}
                          style={{
                            flex: 1,
                            borderRadius: 9,
                            padding: '7px 6px',
                            fontSize: 10.5,
                            fontWeight: 700,
                            cursor: 'pointer',
                            border:
                              marketMode === 'cargo_market'
                                ? '1px solid rgba(56, 189, 248, 0.7)'
                                : '1px solid rgba(255,255,255,0.1)',
                            backgroundColor:
                              marketMode === 'cargo_market'
                                ? 'rgba(56, 189, 248, 0.18)'
                                : 'rgba(2, 6, 23, 0.55)',
                            color: marketMode === 'cargo_market' ? '#7dd3fc' : '#94a3b8',
                          }}
                        >
                          Trailer Sendiri
                        </button>
                      </div>

                      {/* Save Slot Picker */}
                      <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
                        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                          <span style={{ fontSize: 10.5, color: '#cbd5e1', fontWeight: 600 }}>
                            Pilih Simpanan Game
                          </span>
                          <button
                            onClick={handleRefresh}
                            style={{
                              background: 'none',
                              border: 'none',
                              color: '#38bdf8',
                              fontSize: 10,
                              fontWeight: 600,
                              cursor: 'pointer',
                              padding: 0,
                            }}
                          >
                            Cari ulang
                          </button>
                        </div>

                        {saveSlots.length === 0 ? (
                          <div
                            style={{
                              fontSize: 10.5,
                              color: '#fca5a5',
                              backgroundColor: 'rgba(239, 68, 68, 0.12)',
                              border: '1px solid rgba(248, 113, 113, 0.25)',
                              borderRadius: 9,
                              padding: '7px 9px',
                              lineHeight: 1.4,
                            }}
                          >
                            Simpanan belum ditemukan. Lakukan Simpan Cepat (Quick Save) di game lalu tekan Cari ulang.
                          </div>
                        ) : (
                          <select
                            value={selectedSlot?.path || ''}
                            onChange={(e) => setSelectedSavePath(e.target.value)}
                            style={{
                              width: '100%',
                              backgroundColor: 'rgba(2, 6, 23, 0.85)',
                              color: '#e2e8f0',
                              border: '1px solid rgba(255,255,255,0.14)',
                              borderRadius: 9,
                              padding: '7px 8px',
                              fontSize: 11,
                              outline: 'none',
                            }}
                          >
                            {saveSlots.map((slot) => (
                              <option key={slot.id} value={slot.path}>
                                {slot.label} ({slot.profileName}) • {formatRelativeSaveTime(slot.modifiedMs)}
                              </option>
                            ))}
                          </select>
                        )}
                      </div>

                      {/* 3-Step Short Guide */}
                      <div
                        style={{
                          fontSize: 10.5,
                          color: '#94a3b8',
                          backgroundColor: 'rgba(2, 6, 23, 0.45)',
                          borderRadius: 9,
                          padding: '7px 9px',
                          lineHeight: 1.45,
                        }}
                      >
                        1. Lakukan Simpan Cepat (Quick Save) di dalam game.
                        <br />
                        2. Tekan <strong>Pasang Pekerjaan</strong> di bawah ini.
                        <br />
                        3. Muat ulang simpanan itu di game, lalu ambil muatan di{' '}
                        <strong style={{ color: '#e2e8f0' }}>{activeOrder.dispatchFromCity}</strong>.
                      </div>

                      {/* Dispatch Action Button */}
                      <button
                        disabled={busy || !selectedSlot}
                        onClick={handleDispatchSave}
                        style={{
                          width: '100%',
                          background:
                            busy || !selectedSlot
                              ? 'rgba(71, 85, 105, 0.5)'
                              : 'linear-gradient(135deg, #f97316 0%, #ea580c 100%)',
                          color: '#ffffff',
                          border: 'none',
                          borderRadius: 10,
                          padding: '9px 12px',
                          fontSize: 12,
                          fontWeight: 700,
                          cursor: busy || !selectedSlot ? 'not-allowed' : 'pointer',
                          display: 'flex',
                          alignItems: 'center',
                          justifyContent: 'center',
                          gap: 6,
                        }}
                      >
                        <Package size={14} />
                        {busy ? 'Memproses...' : 'Pasang Pekerjaan ke Simpanan'}
                      </button>

                      {/* Restore Backup Button */}
                      {selectedSlot?.hasBackup && (
                        <button
                          disabled={busy}
                          onClick={handleRestoreBackup}
                          style={{
                            width: '100%',
                            background: 'rgba(255,255,255,0.06)',
                            color: '#cbd5e1',
                            border: '1px solid rgba(255,255,255,0.12)',
                            borderRadius: 9,
                            padding: '6px 10px',
                            fontSize: 10.5,
                            fontWeight: 600,
                            cursor: busy ? 'not-allowed' : 'pointer',
                            display: 'flex',
                            alignItems: 'center',
                            justifyContent: 'center',
                            gap: 5,
                          }}
                        >
                          <RotateCcw size={12} />
                          Pulihkan Simpanan Awal
                        </button>
                      )}
                    </div>
                  )}

                  {/* STEP B: 1-Click Link Active Job (saat storing_claimed) */}
                  {activeOrder.status === 'storing_claimed' && (
                    <div style={cardStyle}>
                      <span style={labelStyle}>Tautkan Perjalanan</span>
                      {matchingJob ? (
                        <>
                          <div
                            style={{
                              backgroundColor: 'rgba(16, 185, 129, 0.12)',
                              border: '1px solid rgba(52, 211, 153, 0.3)',
                              borderRadius: 10,
                              padding: '8px 10px',
                              fontSize: 11,
                              color: '#d1fae5',
                              lineHeight: 1.4,
                            }}
                          >
                            <div style={{ fontWeight: 700 }}>
                              Perjalanan Cocok Ditemukan (#{matchingJob.jobId})
                            </div>
                            <div style={{ fontSize: 10.5, opacity: 0.9, marginTop: 2 }}>
                              {matchingJob.sourceCity} → {matchingJob.destinationCity} • {matchingJob.cargoName}
                            </div>
                          </div>
                          <button
                            disabled={busy}
                            onClick={() => handleLinkJob(matchingJob.jobId)}
                            style={{
                              width: '100%',
                              background: 'linear-gradient(135deg, #10b981 0%, #059669 100%)',
                              color: '#ffffff',
                              border: 'none',
                              borderRadius: 10,
                              padding: '9px 12px',
                              fontSize: 12,
                              fontWeight: 700,
                              cursor: busy ? 'not-allowed' : 'pointer',
                              display: 'flex',
                              alignItems: 'center',
                              justifyContent: 'center',
                              gap: 6,
                            }}
                          >
                            <Link2 size={14} />
                            Tautkan Perjalanan Aktif
                          </button>
                        </>
                      ) : linkableJobId ? (
                        <>
                          <div style={{ fontSize: 11, color: '#cbd5e1', lineHeight: 1.4 }}>
                            Terdeteksi perjalanan aktif <strong>#{linkableJobId}</strong> ({telemetry.city_src} → {telemetry.city_dst}).
                          </div>
                          <button
                            disabled={busy}
                            onClick={() => handleLinkJob(linkableJobId)}
                            style={{
                              width: '100%',
                              background: 'linear-gradient(135deg, #0284c7 0%, #0369a1 100%)',
                              color: '#ffffff',
                              border: 'none',
                              borderRadius: 10,
                              padding: '9px 12px',
                              fontSize: 12,
                              fontWeight: 700,
                              cursor: busy ? 'not-allowed' : 'pointer',
                              display: 'flex',
                              alignItems: 'center',
                              justifyContent: 'center',
                              gap: 6,
                            }}
                          >
                            <Link2 size={14} />
                            Tautkan Perjalanan #{linkableJobId}
                          </button>
                        </>
                      ) : (
                        <div style={{ fontSize: 11, color: '#94a3b8', lineHeight: 1.45 }}>
                          Setelah mengambil muatan di dalam game, tekan tombol muat ulang di kanan atas agar perjalanan Anda muncul dan bisa ditautkan dalam satu klik.
                        </div>
                      )}
                    </div>
                  )}

                  {/* STEP C: Dalam Perjalanan (GPS Auto-Update, Quick Notes, Confirm Arrival) */}
                  {activeOrder.status === 'storing_in_transit' && (
                    <>
                      <div style={cardStyle}>
                        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                          <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                            <Navigation size={13} color="#38bdf8" />
                            <span style={{ fontSize: 11.5, fontWeight: 700, color: '#7dd3fc' }}>
                              Pelacakan Rute Otomatis Aktif
                            </span>
                          </div>
                          {activeOrder.linkedJobId && (
                            <span style={{ fontSize: 10, color: '#94a3b8', fontWeight: 700 }}>
                              Job #{activeOrder.linkedJobId}
                            </span>
                          )}
                        </div>
                        <div style={{ fontSize: 10.5, color: '#94a3b8', lineHeight: 1.4 }}>
                          Posisi kota atau progres jarak Anda akan dilaporkan otomatis ke tiket Discord selama perjalanan berlangsung.
                        </div>
                      </div>

                      {/* Quick RP Notes */}
                      <div style={cardStyle}>
                        <span style={labelStyle}>Kirim Kabar Cepat ke Pemilik</span>
                        <div style={{ display: 'flex', flexDirection: 'column', gap: 6 }}>
                          {QUICK_NOTES.map((note) => (
                            <button
                              key={note}
                              disabled={busy}
                              onClick={() => handleQuickNote(note)}
                              style={{
                                textAlign: 'left',
                                backgroundColor: 'rgba(15, 23, 42, 0.65)',
                                border: '1px solid rgba(255,255,255,0.09)',
                                borderRadius: 9,
                                padding: '7px 9px',
                                fontSize: 11,
                                color: '#e2e8f0',
                                cursor: busy ? 'not-allowed' : 'pointer',
                                display: 'flex',
                                alignItems: 'center',
                                justifyContent: 'space-between',
                                gap: 8,
                              }}
                            >
                              <span>{note}</span>
                              <Send size={11} color="#38bdf8" style={{ flexShrink: 0 }} />
                            </button>
                          ))}
                        </div>
                      </div>

                      {/* Recent Notes */}
                      {activeOrder.progressNotes && activeOrder.progressNotes.length > 0 && (
                        <div style={cardStyle}>
                          <span style={labelStyle}>Catatan Terbaru</span>
                          <div style={{ display: 'flex', flexDirection: 'column', gap: 6 }}>
                            {activeOrder.progressNotes.slice(-3).reverse().map((n, idx) => (
                              <div
                                key={idx}
                                style={{
                                  fontSize: 10.5,
                                  color: '#cbd5e1',
                                  backgroundColor: 'rgba(2, 6, 23, 0.5)',
                                  borderRadius: 8,
                                  padding: '6px 8px',
                                  lineHeight: 1.35,
                                }}
                              >
                                <div style={{ display: 'flex', justifyContent: 'space-between', marginBottom: 2 }}>
                                  <span style={{ fontWeight: 700, color: n.autoGenerated ? '#38bdf8' : '#e2e8f0' }}>
                                    {n.autoGenerated ? 'Laporan Otomatis' : n.authorName}
                                  </span>
                                  {n.currentCity && (
                                    <span style={{ fontSize: 9.5, color: '#94a3b8' }}>{n.currentCity}</span>
                                  )}
                                </div>
                                <div>{n.message}</div>
                              </div>
                            ))}
                          </div>
                        </div>
                      )}

                      {/* Confirm Arrival & Payout */}
                      <div style={cardStyle}>
                        <span style={labelStyle}>Konfirmasi Kedatangan</span>
                        {isJobCompleted ? (
                          <div style={{ fontSize: 11, color: '#a7f3d0', lineHeight: 1.4 }}>
                            Pengiriman #{matchingJob?.jobId} sudah tercatat selesai. Anda bisa langsung mencairkan upah sekarang.
                          </div>
                        ) : (
                          <div style={{ fontSize: 11, color: '#94a3b8', lineHeight: 1.4 }}>
                            Selesaikan pengantaran hingga muncul laporan selesai di game, lalu tekan muat ulang sebelum konfirmasi.
                          </div>
                        )}

                        {confirmArrival ? (
                          <div style={{ display: 'flex', gap: 6 }}>
                            <button
                              disabled={busy}
                              onClick={handleConfirmArrival}
                              style={{
                                flex: 1,
                                background: 'linear-gradient(135deg, #10b981 0%, #059669 100%)',
                                color: '#ffffff',
                                border: 'none',
                                borderRadius: 9,
                                padding: '8px 10px',
                                fontSize: 11.5,
                                fontWeight: 700,
                                cursor: busy ? 'not-allowed' : 'pointer',
                              }}
                            >
                              Ya, Cairkan Upah
                            </button>
                            <button
                              onClick={() => setConfirmArrival(false)}
                              style={{
                                background: 'rgba(255,255,255,0.08)',
                                color: '#cbd5e1',
                                border: 'none',
                                borderRadius: 9,
                                padding: '8px 12px',
                                fontSize: 11.5,
                                fontWeight: 600,
                                cursor: 'pointer',
                              }}
                            >
                              Batal
                            </button>
                          </div>
                        ) : (
                          <button
                            disabled={busy}
                            onClick={() => setConfirmArrival(true)}
                            style={{
                              width: '100%',
                              background: isJobCompleted
                                ? 'linear-gradient(135deg, #10b981 0%, #059669 100%)'
                                : 'rgba(51, 65, 85, 0.85)',
                              color: '#ffffff',
                              border: 'none',
                              borderRadius: 10,
                              padding: '9px 12px',
                              fontSize: 12,
                              fontWeight: 700,
                              cursor: busy ? 'not-allowed' : 'pointer',
                              display: 'flex',
                              alignItems: 'center',
                              justifyContent: 'center',
                              gap: 6,
                            }}
                          >
                            <CheckCircle2 size={14} />
                            Konfirmasi Sudah Sampai (+{formatNumber(activeOrder.crewPayoutAmount)} NC)
                          </button>
                        )}
                      </div>
                    </>
                  )}

                  {/* STEP D: Ready to Service */}
                  {activeOrder.status === 'ready_to_service' && (
                    <div style={cardStyle}>
                      <div style={{ display: 'flex', alignItems: 'center', gap: 6, color: '#34d399', fontWeight: 700, fontSize: 12 }}>
                        <ShieldCheck size={16} />
                        Kedatangan Terkonfirmasi
                      </div>
                      <div style={{ fontSize: 11, color: '#cbd5e1', lineHeight: 1.45 }}>
                        Upah pengiriman telah masuk ke saldo Anda. Mulai pengerjaan servis armada agar proses perbaikan langsung berjalan (durasi {activeOrder.serviceDurationDays || 1} hari).
                      </div>
                      {confirmStartService ? (
                        <div style={{ display: 'flex', gap: 6 }}>
                          <button
                            disabled={busy}
                            onClick={handleStartService}
                            style={{
                              flex: 1,
                              background: 'linear-gradient(135deg, #38bdf8 0%, #0284c7 100%)',
                              color: '#ffffff',
                              border: 'none',
                              borderRadius: 9,
                              padding: '8px 10px',
                              fontSize: 11.5,
                              fontWeight: 700,
                              cursor: busy ? 'not-allowed' : 'pointer',
                            }}
                          >
                            Ya, Mulai Servis
                          </button>
                          <button
                            onClick={() => setConfirmStartService(false)}
                            style={{
                              background: 'rgba(255,255,255,0.08)',
                              color: '#cbd5e1',
                              border: 'none',
                              borderRadius: 9,
                              padding: '8px 12px',
                              fontSize: 11.5,
                              fontWeight: 600,
                              cursor: 'pointer',
                            }}
                          >
                            Batal
                          </button>
                        </div>
                      ) : (
                        <button
                          disabled={busy}
                          onClick={() => setConfirmStartService(true)}
                          style={{
                            width: '100%',
                            background: 'linear-gradient(135deg, #38bdf8 0%, #0284c7 100%)',
                            color: '#ffffff',
                            border: 'none',
                            borderRadius: 10,
                            padding: '9px 12px',
                            fontSize: 12,
                            fontWeight: 700,
                            cursor: busy ? 'not-allowed' : 'pointer',
                            display: 'flex',
                            alignItems: 'center',
                            justifyContent: 'center',
                            gap: 6,
                          }}
                        >
                          <Wrench size={14} />
                          Mulai Servis Armada
                        </button>
                      )}
                    </div>
                  )}
                </>
              )}
            </>
          )}

          {/* TAB 2: PAPAN SPK */}
          {tab === 'board' && (
            <>
              {/* Filter Bar */}
              <div style={{ display: 'flex', gap: 6 }}>
                {(
                  [
                    ['all', 'Semua'],
                    ['storing_parts', 'Sparepart'],
                    ['storing_towing', 'Towing'],
                  ] as const
                ).map(([val, lbl]) => (
                  <button
                    key={val}
                    onClick={() => setBoardFilter(val)}
                    style={{
                      flex: 1,
                      borderRadius: 8,
                      padding: '5px 6px',
                      fontSize: 10.5,
                      fontWeight: 700,
                      cursor: 'pointer',
                      border:
                        boardFilter === val
                          ? '1px solid rgba(56, 189, 248, 0.65)'
                          : '1px solid rgba(255,255,255,0.08)',
                      backgroundColor:
                        boardFilter === val ? 'rgba(56, 189, 248, 0.16)' : 'rgba(15, 23, 42, 0.55)',
                      color: boardFilter === val ? '#7dd3fc' : '#94a3b8',
                    }}
                  >
                    {lbl}
                  </button>
                ))}
              </div>

              {filteredOrders.length === 0 ? (
                <div style={{ ...cardStyle, alignItems: 'center', textAlign: 'center', padding: '24px 14px' }}>
                  <CheckCircle2 size={26} color="#34d399" />
                  <div style={{ fontSize: 12.5, fontWeight: 700, color: '#f8fafc' }}>
                    Tidak Ada SPK Menunggu
                  </div>
                  <div style={{ fontSize: 11, color: '#94a3b8', lineHeight: 1.4 }}>
                    Semua permintaan Storing untuk game ini sudah ditangani kru.
                  </div>
                </div>
              ) : (
                filteredOrders.map((order) => {
                  const isConfirming = confirmClaimId === order.id;
                  const canClaim = !busy && !activeOrder && !isOnCooldown;
                  return (
                    <div key={order.id} style={cardStyle}>
                      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                        <span style={{ fontSize: 12, fontWeight: 800, color: '#fdba74' }}>
                          {order.spkNumber}
                        </span>
                        <span
                          style={{
                            fontSize: 9.5,
                            fontWeight: 700,
                            padding: '2px 7px',
                            borderRadius: 99,
                            backgroundColor:
                              order.serviceMode === 'storing_towing'
                                ? 'rgba(244, 63, 94, 0.18)'
                                : 'rgba(56, 189, 248, 0.16)',
                            color: order.serviceMode === 'storing_towing' ? '#fda4af' : '#7dd3fc',
                          }}
                        >
                          {formatModeLabel(order.serviceMode)}
                        </span>
                      </div>

                      <div style={{ display: 'flex', alignItems: 'center', gap: 5, fontSize: 12, fontWeight: 700 }}>
                        <span style={{ color: '#f8fafc' }}>{order.dispatchFromCity}</span>
                        <ArrowRight size={12} color="#64748b" />
                        <span style={{ color: '#34d399' }}>{order.dispatchToCity}</span>
                        <span style={{ marginLeft: 'auto', fontSize: 10.5, color: '#94a3b8', fontWeight: 600 }}>
                          ~{formatNumber(order.estimatedDistanceKm)} km
                        </span>
                      </div>

                      <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: 11 }}>
                        <span style={{ color: '#cbd5e1' }}>
                          {order.fleetNumber} • {order.ownerName}
                        </span>
                        <span style={{ color: '#facc15', fontWeight: 800 }}>
                          +{formatNumber(order.crewPayoutAmount)} NC
                        </span>
                      </div>

                      {isConfirming ? (
                        <div style={{ display: 'flex', gap: 6, marginTop: 2 }}>
                          <button
                            disabled={busy}
                            onClick={() => handleClaim(order.id)}
                            style={{
                              flex: 1,
                              background: 'linear-gradient(135deg, #f97316 0%, #ea580c 100%)',
                              color: '#ffffff',
                              border: 'none',
                              borderRadius: 9,
                              padding: '7px 10px',
                              fontSize: 11,
                              fontWeight: 700,
                              cursor: 'pointer',
                            }}
                          >
                            Ya, Ambil Tugas Ini
                          </button>
                          <button
                            onClick={() => setConfirmClaimId(null)}
                            style={{
                              background: 'rgba(255,255,255,0.08)',
                              color: '#cbd5e1',
                              border: 'none',
                              borderRadius: 9,
                              padding: '7px 10px',
                              fontSize: 11,
                              fontWeight: 600,
                              cursor: 'pointer',
                            }}
                          >
                            Batal
                          </button>
                        </div>
                      ) : (
                        <button
                          disabled={!canClaim}
                          onClick={() => setConfirmClaimId(order.id)}
                          style={{
                            width: '100%',
                            marginTop: 2,
                            background: canClaim
                              ? 'rgba(249, 115, 22, 0.2)'
                              : 'rgba(51, 65, 85, 0.5)',
                            color: canClaim ? '#fdba74' : '#64748b',
                            border: canClaim
                              ? '1px solid rgba(251, 146, 60, 0.45)'
                              : '1px solid rgba(255,255,255,0.06)',
                            borderRadius: 9,
                            padding: '7px 10px',
                            fontSize: 11,
                            fontWeight: 700,
                            cursor: canClaim ? 'pointer' : 'not-allowed',
                          }}
                        >
                          {activeOrder
                            ? 'Selesaikan Misi Aktif Dulu'
                            : isOnCooldown
                            ? 'Sedang Masa Jeda'
                            : 'Ambil Tugas'}
                        </button>
                      )}
                    </div>
                  );
                })
              )}
            </>
          )}

          {/* TAB 3: RINGKASAN KRU */}
          {tab === 'summary' && (
            <>
              <div style={cardStyle}>
                <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                  <div>
                    <div style={{ fontSize: 13, fontWeight: 800, color: '#ffffff' }}>
                      {telemetry.driver_name || 'Kru Storing'}
                    </div>
                    <div style={{ fontSize: 11, color: '#fdba74', fontWeight: 600, marginTop: 2 }}>
                      {formatTierLabel(tier)}
                    </div>
                  </div>
                  <span
                    style={{
                      fontSize: 10,
                      fontWeight: 700,
                      padding: '3px 8px',
                      borderRadius: 99,
                      backgroundColor: isOnCooldown
                        ? 'rgba(239, 68, 68, 0.18)'
                        : 'rgba(52, 211, 153, 0.16)',
                      color: isOnCooldown ? '#fca5a5' : '#34d399',
                    }}
                  >
                    {isOnCooldown ? 'Masa Jeda' : 'Siap Bertugas'}
                  </span>
                </div>
              </div>

              <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
                <div style={cardStyle}>
                  <span style={labelStyle}>Misi Selesai</span>
                  <div style={{ fontSize: 20, fontWeight: 800, color: '#38bdf8' }}>
                    {stats.completedDeliveries}
                  </div>
                </div>
                <div style={cardStyle}>
                  <span style={labelStyle}>Rating Kru</span>
                  <div style={{ display: 'flex', alignItems: 'center', gap: 5, fontSize: 20, fontWeight: 800, color: '#fbbf24' }}>
                    <Star size={17} fill="#fbbf24" color="#fbbf24" />
                    {stats.avgRating !== null ? stats.avgRating.toFixed(1) : '-'}
                  </div>
                </div>
              </div>

              <div style={cardStyle}>
                <span style={labelStyle}>Total Upah Storing</span>
                <div style={{ fontSize: 22, fontWeight: 800, color: '#34d399' }}>
                  {formatNumber(stats.totalEarnings)} NC
                </div>
              </div>

              <div style={{ ...cardStyle, fontSize: 11, color: '#94a3b8', lineHeight: 1.45 }}>
                <div style={{ display: 'flex', alignItems: 'center', gap: 6, color: '#e2e8f0', fontWeight: 700 }}>
                  <Clock size={13} color="#fb923c" />
                  Catatan Tugas Lapangan
                </div>
                <div>
                  Jaga kecepatan sesuai batas Real Miles selama membawa suku cadang atau menarik armada agar pencairan upah berjalan lancar.
                </div>
              </div>
            </>
          )}
        </div>
      </div>
    </div>
  );
};
