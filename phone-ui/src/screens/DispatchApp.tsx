import React, { useState } from 'react';
import { TelemetryData } from '../types/telemetry';
import {
  AlertTriangle,
  ArrowRight,
  Award,
  CheckCircle2,
  ChevronLeft,
  ClipboardList,
  Navigation,
  Receipt,
  ShieldAlert,
  ShieldCheck,
  Sparkles,
  Star,
  Truck,
  XCircle,
} from 'lucide-react';

interface Props {
  telemetry: TelemetryData;
  onBack: () => void;
}

export const DispatchApp: React.FC<Props> = ({ telemetry, onBack }) => {
  const [tab, setTab] = useState<'waybill' | 'receipt'>('waybill');

  const plannedKm = telemetry.planned_distance_km || 0;
  const drivenKm = telemetry.distance_km || 0;
  const navRemainKm = telemetry.nav_distance_km || 0;
  const maxCapKm = Math.round(plannedKm * 1.25);
  const effectiveKm =
    plannedKm > 0 ? Math.min(Math.max(drivenKm, plannedKm), maxCapKm) : Math.max(0, drivenKm);

  const lockedRate =
    telemetry.active_job_locked_price && telemetry.active_job_locked_price > 0
      ? telemetry.active_job_locked_price
      : 1.5;
  const specialMult = telemetry.is_special_job ? 2 : 1;
  const estBaseNc = Math.round(effectiveKm * lockedRate * specialMult);

  const routeProgressPct =
    plannedKm > 0
      ? Math.min(100, Math.max(0, ((plannedKm - navRemainKm) / plannedKm) * 100))
      : 0;

  const accumCargoDmg = (telemetry.job_accum_cargo_damage ?? telemetry.cargo_damage ?? 0) * 100;
  const accumTruckDmg = (telemetry.job_accum_vehicle_damage ?? 0) * 100;
  const accumTrailerDmg = (telemetry.job_accum_trailer_damage ?? 0) * 100;

  const isCoach = telemetry.job_category === 'coach';
  const isCar = telemetry.job_category === 'car';
  const coachStops = Array.isArray(telemetry.coach_stops) ? telemetry.coach_stops : [];
  const coachSatisfaction = telemetry.coach_satisfaction ?? 100;
  const comfortScore = telemetry.comfort_score ?? 100;

  const isAts =
    !isCoach &&
    !isCar &&
    (telemetry.game_id === 'ats' || telemetry.game_id === 'amtrucks' || telemetry.game_id === '2');
  const realMilesSpeedLimit = isCar ? 140 : isCoach ? 110 : isAts ? 130 : 100;
  const invalidSpeedLimit = 180;

  const overspeedSec = telemetry.overspeed_continuous_sec || 0;
  const invalidSec = telemetry.invalid_speed_continuous_sec || 0;
  const speedGraceLimit = telemetry.speed_grace_limit_sec || 20;
  const invalidGraceLimit = telemetry.invalid_grace_limit_sec || 10;

  const topSpeedKmh = Math.round(telemetry.job_max_speed_kmh || 0);
  const isInvalidSpeed = Boolean(telemetry.sustained_invalid_stats);
  const isRaceMiles = !isInvalidSpeed && Boolean(telemetry.sustained_race_miles);
  const isInGraceRace = !isRaceMiles && !isInvalidSpeed && overspeedSec > 0.2;
  const isInGraceInvalid = !isInvalidSpeed && invalidSec > 0.2;

  const fuelUsedL = telemetry.job_fuel_consumed_liters || 0;
  const avgLPer100Km = drivenKm > 5 ? (fuelUsedL / drivenKm) * 100 : 0;

  const cvarList = isCoach || isCar
    ? [
        telemetry.hc_traffic_ok,
        telemetry.hc_fatigue_ok,
        telemetry.hc_police_ok,
        telemetry.hc_parking_ok,
        telemetry.hc_road_events_ok,
        telemetry.hc_rain_prob_ok,
        telemetry.hc_fuel_simulation_ok,
        telemetry.hc_air_brake_ok,
      ]
    : [
        telemetry.hc_traffic_ok,
        telemetry.hc_fatigue_ok,
        telemetry.hc_police_ok,
        telemetry.hc_parking_ok,
        telemetry.hc_road_events_ok,
        telemetry.hc_rain_prob_ok,
        telemetry.hc_advanced_coupling_ok,
        telemetry.hc_fuel_simulation_ok,
        telemetry.hc_air_brake_ok,
      ];
  const totalRequiredCvars = isCoach || isCar ? 8 : 9;
  const passedCvars = cvarList.filter(Boolean).length;
  const allCvarsOk = passedCvars === totalRequiredCvars && !telemetry.hc_forbidden_mods_found;

  const hcDisqualified =
    Boolean(telemetry.hardcore_disqualified) ||
    telemetry.hardcore_eligible_at_start === false ||
    (!isCoach && !isCar && Boolean(telemetry.hardcore_auto_park_used)) ||
    Boolean(telemetry.hardcore_warp_detected) ||
    Boolean(telemetry.hc_forbidden_mods_found) ||
    (isCoach && coachSatisfaction < 60) ||
    isRaceMiles ||
    isInvalidSpeed;

  const hasReceipt = Boolean(telemetry.has_last_job_receipt);
  const hasMatchedFleet = Boolean(telemetry.has_matched_fleet && telemetry.fleet_number);
  const hasActiveJob = Boolean(
    telemetry.job_active || (telemetry.active_job_db_id && telemetry.active_job_db_id !== '0')
  );
  const isResumedJob = Boolean(
    telemetry.is_resumed_job || telemetry.active_job_sync_status?.toLowerCase().includes('resumed')
  );

  const formatSyncStatus = (raw?: string, active?: boolean): string => {
    const val = (raw || '').toLowerCase();
    if (!val) return active ? 'Berjalan' : 'Siap Mencatat';
    if (val.includes('offline') || val.includes('queue') || val.includes('vault')) return 'Mode Offline';
    if (val.includes('resumed')) return 'Dilanjutkan';
    if (val.includes('syncing') || val.includes('saving')) return 'Menyimpan...';
    if (val.includes('error') || val.includes('fail')) return 'Menunggu Koneksi';
    if (val.includes('idle') || val.includes('ready') || val.includes('standby')) return 'Siap Mencatat';
    return active ? 'Berjalan' : 'Siap Mencatat';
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
            color: '#fbbf24',
            background: 'none',
            border: 'none',
            cursor: 'pointer',
            padding: 0,
          }}
        >
          <ChevronLeft size={15} />
          <span>Beranda</span>
        </button>
        <span style={{ fontSize: 13.5, fontWeight: 700, color: '#ffffff', letterSpacing: '-0.01em' }}>
          Tugas & Pengiriman
        </span>
        <span
          style={{
            fontSize: 9.5,
            fontWeight: 800,
            padding: '2px 7px',
            borderRadius: 6,
            backgroundColor: hasActiveJob
              ? (isResumedJob ? 'rgba(56, 189, 248, 0.18)' : 'rgba(251, 191, 36, 0.18)')
              : 'rgba(56, 189, 248, 0.15)',
            color: hasActiveJob ? (isResumedJob ? '#38bdf8' : '#fbbf24') : '#38bdf8',
          }}
        >
          {hasActiveJob ? (isResumedJob ? 'DILANJUTKAN' : 'BERJALAN') : 'SIAP'}
        </span>
      </div>

      {/* Offline / Local Vault Queue Pill */}
      {(telemetry.is_offline_mode || (telemetry.pending_offline_jobs_count || 0) > 0) && (
        <div
          style={{
            marginTop: 8,
            padding: '6px 10px',
            borderRadius: 9,
            backgroundColor: 'rgba(245, 158, 11, 0.14)',
            border: '1px solid rgba(245, 158, 11, 0.35)',
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'space-between',
            gap: 8,
          }}
        >
          <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
            <span
              style={{
                width: 7,
                height: 7,
                borderRadius: '50%',
                backgroundColor: '#f59e0b',
                display: 'inline-block',
                flexShrink: 0,
              }}
            />
            <span style={{ fontSize: 10.5, fontWeight: 700, color: '#fcd34d' }}>
              {(telemetry.pending_offline_jobs_count || 0) > 0
                ? `${telemetry.pending_offline_jobs_count} Tugas Menunggu Terkirim`
                : 'Mode Offline'}
            </span>
          </div>
          <span style={{ fontSize: 9.5, color: '#fde68a', fontWeight: 600 }}>
            Tersimpan di PC
          </span>
        </div>
      )}

      {/* Segmented Control: [Waybill Rute] [Slip Paycheck] */}
      <div
        style={{
          display: 'grid',
          gridTemplateColumns: '1fr 1fr',
          backgroundColor: 'rgba(15, 23, 42, 0.85)',
          borderRadius: 11,
          padding: 3,
          margin: '10px 0',
          border: '1px solid var(--border-subtle)',
        }}
      >
        <button
          onClick={() => setTab('waybill')}
          style={{
            padding: '6px 0',
            borderRadius: 8,
            fontSize: 11,
            fontWeight: tab === 'waybill' ? 700 : 500,
            color: tab === 'waybill' ? '#020617' : '#94a3b8',
            backgroundColor: tab === 'waybill' ? '#fbbf24' : 'transparent',
            border: 'none',
            cursor: 'pointer',
            transition: 'all 0.16s ease',
          }}
        >
          {hasActiveJob ? (isResumedJob ? 'Tugas Dilanjutkan' : 'Tugas Aktif') : 'Status Tugas'}
        </button>
        <button
          onClick={() => setTab('receipt')}
          style={{
            padding: '6px 0',
            borderRadius: 8,
            fontSize: 11,
            fontWeight: tab === 'receipt' ? 700 : 500,
            color: tab === 'receipt' ? '#020617' : '#94a3b8',
            backgroundColor: tab === 'receipt' ? '#fbbf24' : 'transparent',
            border: 'none',
            cursor: 'pointer',
            transition: 'all 0.16s ease',
          }}
        >
          Slip Gaji {hasReceipt ? '•' : ''}
        </button>
      </div>

      {/* Scrollable Content */}
      <div data-scroll-container="true" className="scroll-area">
        <div
          style={{
            display: 'flex',
            flexDirection: 'column',
            gap: 10,
            paddingBottom: 24,
          }}
        >
          {tab === 'waybill' ? (
            !hasActiveJob ? (
              /* ============================================================
               * STANDBY / CAB FREE ROAM VIEW (RICH PRE-FLIGHT & RULES HUB)
               * ============================================================ */
              <>
                {/* 1. Hero Dispatch Status Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 10,
                  }}
                >
                  <div style={{ display: 'flex', alignItems: 'center', gap: 11 }}>
                    <div
                      style={{
                        width: 44,
                        height: 44,
                        borderRadius: 12,
                        backgroundColor: 'rgba(251, 191, 36, 0.14)',
                        border: '1.5px solid rgba(251, 191, 36, 0.35)',
                        display: 'flex',
                        alignItems: 'center',
                        justifyContent: 'center',
                        color: '#fbbf24',
                        flexShrink: 0,
                      }}
                    >
                      <Navigation size={21} />
                    </div>
                    <div style={{ minWidth: 0, flex: 1 }}>
                      <div
                        style={{
                          fontSize: 9.5,
                          fontWeight: 800,
                          color: '#38bdf8',
                          letterSpacing: '0.06em',
                        }}
                      >
                        PELACAK SIAP
                      </div>
                      <div style={{ fontSize: 15, fontWeight: 800, color: '#ffffff', marginTop: 1 }}>
                        Mode Bebas
                      </div>
                      <div style={{ fontSize: 10.5, color: '#94a3b8', marginTop: 1 }}>
                        Ambil pekerjaan di Freight Market, Cargo Market, atau External Market.
                      </div>
                    </div>
                  </div>

                  {/* Session & Server Info Grid */}
                  <div
                    className="tabular-nums"
                    style={{
                      display: 'grid',
                      gridTemplateColumns: '1fr 1fr',
                      gap: 7,
                    }}
                  >
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '7px 9px',
                      }}
                    >
                      <div style={{ fontSize: 9, color: '#94a3b8', fontWeight: 600 }}>MODE SERVER</div>
                      <div style={{ fontSize: 11.5, fontWeight: 800, color: '#34d399', marginTop: 1 }}>
                        {telemetry.server_mode || 'Singleplayer'}
                      </div>
                    </div>
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '7px 9px',
                      }}
                    >
                      <div style={{ fontSize: 9, color: '#94a3b8', fontWeight: 600 }}>STATUS PENCATATAN</div>
                      <div style={{ fontSize: 11, fontWeight: 700, color: '#e2e8f0', marginTop: 1 }}>
                        {formatSyncStatus(telemetry.active_job_sync_status, false)}
                      </div>
                    </div>
                  </div>

                  {hasReceipt && (
                    <button
                      onClick={() => setTab('receipt')}
                      style={{
                        width: '100%',
                        padding: '8px 12px',
                        borderRadius: 9,
                        backgroundColor: 'rgba(251, 191, 36, 0.15)',
                        border: '1px solid rgba(251, 191, 36, 0.35)',
                        color: '#fde047',
                        fontSize: 11,
                        fontWeight: 700,
                        cursor: 'pointer',
                      }}
                    >
                      Lihat Slip Gaji Terakhir →
                    </button>
                  )}
                </div>

                {/* 2. Pre-Trip Vehicle & Hardcore Readiness Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '13px 14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 8,
                  }}
                >
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                      <Truck size={13} color="#34d399" />
                      <span style={{ fontSize: 10, fontWeight: 800, color: '#34d399', letterSpacing: '0.05em' }}>
                        KESIAPAN ARMADA & SIMULASI
                      </span>
                    </div>
                    <span
                      style={{
                        fontSize: 9,
                        fontWeight: 800,
                        padding: '2px 6px',
                        borderRadius: 5,
                        backgroundColor: hasMatchedFleet
                          ? 'rgba(52, 211, 153, 0.16)'
                          : 'rgba(251, 191, 36, 0.16)',
                        color: hasMatchedFleet ? '#34d399' : '#fbbf24',
                      }}
                    >
                      {hasMatchedFleet ? `UNIT [${telemetry.fleet_number}]` : 'SEWA'}
                    </span>
                  </div>

                  <div className="tabular-nums" style={{ display: 'flex', flexDirection: 'column', gap: 5, fontSize: 11 }}>
                    <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                      <span style={{ color: '#94a3b8' }}>Kendaraan Aktif</span>
                      <span style={{ fontWeight: 700, color: '#ffffff' }}>
                        {telemetry.truck_name
                          ? `${telemetry.truck_brand || ''} ${telemetry.truck_name}`
                          : 'Belum Terdeteksi'}
                      </span>
                    </div>
                    <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                      <span style={{ color: '#94a3b8' }}>Sisa BBM Tangki Truk</span>
                      <span style={{ fontWeight: 700, color: '#38bdf8' }}>
                        {Math.round(telemetry.fuel || 0)} / {Math.round(telemetry.fuel_capacity || 0)} L
                      </span>
                    </div>
                    <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                      <span style={{ color: '#94a3b8' }}>Pengaturan Hardcore</span>
                      <span
                        style={{
                          fontWeight: 800,
                          color: allCvarsOk ? '#34d399' : '#fbbf24',
                        }}
                      >
                        {passedCvars}/{totalRequiredCvars} Terpenuhi {allCvarsOk ? '(Siap Hardcore)' : '(Reguler)'}
                      </span>
                    </div>
                    <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                      <span style={{ color: '#94a3b8' }}>Bonus Aktif</span>
                      <span style={{ fontWeight: 700, color: '#fde047' }}>
                        {telemetry.nismara_plus_active ? 'Nismara+ (+15%)' : 'Standar'}
                        {telemetry.nc_boost_active ? ' + Voucher' : ''}
                      </span>
                    </div>
                  </div>
                </div>

                {/* 3. VTC Delivery Standards & Penalty-Free Guide Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '13px 14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 8,
                  }}
                >
                  <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                    <ShieldCheck size={13} color="#38bdf8" />
                    <span style={{ fontSize: 10, fontWeight: 800, color: '#38bdf8', letterSpacing: '0.05em' }}>
                      STANDAR PENGIRIMAN BEBAS PENALTI
                    </span>
                  </div>

                  <div className="tabular-nums" style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 6 }}>
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '7px 9px',
                      }}
                    >
                      <div style={{ fontSize: 9, color: '#94a3b8' }}>JARAK MINIMUM</div>
                      <div style={{ fontSize: 11.5, fontWeight: 800, color: '#34d399', marginTop: 1 }}>
                        &gt; 150 km
                      </div>
                      <div style={{ fontSize: 9, color: '#64748b' }}>Hardcore: ≥ 250 km</div>
                    </div>

                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '7px 9px',
                      }}
                    >
                      <div style={{ fontSize: 9, color: '#94a3b8' }}>BATAS KECEPATAN</div>
                      <div style={{ fontSize: 11.5, fontWeight: 800, color: '#34d399', marginTop: 1 }}>
                        ≤ {realMilesSpeedLimit} km/h
                      </div>
                      <div style={{ fontSize: 9, color: '#64748b' }}>
                        Toleransi 20 dtk • Coach ≤110 • Road Trip ≤140
                      </div>
                    </div>

                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '7px 9px',
                      }}
                    >
                      <div style={{ fontSize: 9, color: '#94a3b8' }}>BATAS KERUSAKAN</div>
                      <div style={{ fontSize: 11, fontWeight: 800, color: '#f8fafc', marginTop: 1 }}>
                        Kargo &lt;6% • Truk &lt;11%
                      </div>
                      <div style={{ fontSize: 9, color: '#64748b' }}>Trailer &lt;8%</div>
                    </div>

                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '7px 9px',
                      }}
                    >
                      <div style={{ fontSize: 9, color: '#94a3b8' }}>BATAS JARAK UPAH</div>
                      <div style={{ fontSize: 11.5, fontWeight: 800, color: '#38bdf8', marginTop: 1 }}>
                        Maks +25% Rute
                      </div>
                      <div style={{ fontSize: 9, color: '#64748b' }}>Dari jarak rute</div>
                    </div>
                  </div>
                </div>
              </>
            ) : (
              /* ============================================================
               * ACTIVE WAYBILL CONTRACT VIEW (RICH LIVE TELEMETRY & PAYOUT)
               * ============================================================ */
              <>
                {/* 1. Cargo Manifest & Live Gross Payout Estimate Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid rgba(251, 191, 36, 0.35)',
                    padding: '13px 14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 9,
                  }}
                >
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 5 }}>
                      <ClipboardList size={13} color="#fbbf24" />
                      <span
                        style={{
                          fontSize: 10,
                          fontWeight: 800,
                          color: '#fbbf24',
                          letterSpacing: '0.05em',
                        }}
                      >
                        TUGAS #{telemetry.active_job_db_id || 'AKTIF'}
                      </span>
                    </div>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 5 }}>
                      {isResumedJob && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 800,
                            padding: '2px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(56, 189, 248, 0.2)',
                            color: '#38bdf8',
                            border: '1px solid rgba(56, 189, 248, 0.4)',
                          }}
                        >
                          DILANJUTKAN
                        </span>
                      )}
                      {telemetry.checkpoint_status && telemetry.checkpoint_status !== 'None' && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 700,
                            padding: '2px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(16, 185, 129, 0.2)',
                            color: '#34d399',
                            border: '1px solid rgba(16, 185, 129, 0.4)',
                          }}
                        >
                          ☁ Progres Tersimpan
                        </span>
                      )}
                      {telemetry.is_special_job && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 800,
                            padding: '2px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(244, 63, 94, 0.2)',
                            color: '#fb7185',
                          }}
                        >
                          2X SPESIAL
                        </span>
                      )}
                      <span
                        style={{
                          fontSize: 9.5,
                          fontWeight: 800,
                          padding: '2px 7px',
                          borderRadius: 6,
                          backgroundColor: 'rgba(52, 211, 153, 0.18)',
                          color: '#34d399',
                        }}
                      >
                        {formatSyncStatus(telemetry.active_job_sync_status, true).toUpperCase()}
                      </span>
                    </div>
                  </div>

                  <div>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                      <div style={{ fontSize: 16, fontWeight: 800, color: '#ffffff', lineHeight: 1.2 }}>
                        {isCoach
                          ? 'Layanan Penumpang Coach'
                          : isCar
                          ? telemetry.cargo || 'Perjalanan Road Trip'
                          : telemetry.cargo || 'Kargo Umum'}
                      </div>
                      {isCoach && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 800,
                            padding: '2px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(16, 185, 129, 0.2)',
                            color: '#34d399',
                            border: '1px solid rgba(16, 185, 129, 0.35)',
                          }}
                        >
                          COACH
                        </span>
                      )}
                      {isCar && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 800,
                            padding: '2px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(245, 158, 11, 0.2)',
                            color: '#fbbf24',
                            border: '1px solid rgba(245, 158, 11, 0.35)',
                          }}
                        >
                          ROAD TRIP
                        </span>
                      )}
                    </div>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 7, marginTop: 4, flexWrap: 'wrap' }}>
                      <span className="tabular-nums" style={{ fontSize: 11, color: '#cbd5e1', fontWeight: 600 }}>
                        {isCoach
                          ? `Penumpang: ${telemetry.coach_total_passengers || 0} Orang`
                          : isCar
                          ? 'Mode: Road Trip'
                          : `Berat: ${((telemetry.cargo_mass_kg || 0) / 1000).toFixed(1)} Ton`}
                      </span>
                      <span style={{ color: '#475569' }}>•</span>
                      <span style={{ fontSize: 11, color: '#38bdf8', fontWeight: 700 }}>
                        {telemetry.job_market || (isCoach ? 'Bus Company' : isCar ? 'Road Trip' : 'Freight Market')}
                      </span>
                      <span style={{ color: '#475569' }}>•</span>
                      <span style={{ fontSize: 10.5, color: '#34d399', fontWeight: 700 }}>
                        {hasMatchedFleet ? `[${telemetry.fleet_number}]` : isCoach ? 'Bus Sewa' : isCar ? 'Mobil Sewa' : 'Truk Sewa'}
                      </span>
                    </div>
                  </div>

                  {/* Live Gross Estimate + Locked Rate + Cap */}
                  <div
                    className="tabular-nums"
                    style={{
                      backgroundColor: 'var(--surface-card-elevated)',
                      borderRadius: 10,
                      padding: '8px 10px',
                      border: '1px solid rgba(251, 191, 36, 0.25)',
                      display: 'flex',
                      justifyContent: 'space-between',
                      alignItems: 'center',
                    }}
                  >
                    <div>
                      <div style={{ fontSize: 9, color: '#fde68a', fontWeight: 700 }}>
                        ESTIMASI UPAH DASAR
                      </div>
                      <div style={{ fontSize: 10, color: '#94a3b8', marginTop: 1 }}>
                        Tarif: {lockedRate.toFixed(2)} NC/km • Maks: {maxCapKm.toLocaleString('id-ID')} km
                      </div>
                    </div>
                    <div style={{ textAlign: 'right' }}>
                      <div style={{ fontSize: 15, fontWeight: 900, color: '#fde047' }}>
                        ~{estBaseNc.toLocaleString('id-ID')} NC
                      </div>
                    </div>
                  </div>

                  {/* Company Partner Reputation Badge (Truck & Road Trip only; skipped for Coaches) */}
                  {!isCoach && telemetry.company_rep_available && (() => {
                    const repTier = telemetry.company_rep_tier || 1;
                    const repScore = telemetry.company_rep_score || 0;
                    const repLabel = telemetry.company_rep_tier_label || 'Mitra Baru';
                    const repBonusPct = Math.round((telemetry.company_rep_bonus_pct || 0) * 100);
                    const repEligibleLive = !isRaceMiles && !isInvalidSpeed && accumCargoDmg <= 3.0;
                    const tierColor =
                      repTier >= 5
                        ? '#fbbf24'
                        : repTier === 4
                        ? '#34d399'
                        : repTier === 3
                        ? '#38bdf8'
                        : repTier === 2
                        ? '#a78bfa'
                        : '#94a3b8';

                    return (
                      <div
                        className="tabular-nums"
                        style={{
                          backgroundColor: 'rgba(15, 23, 42, 0.72)',
                          borderRadius: 10,
                          padding: '8px 10px',
                          border: `1px solid ${tierColor}44`,
                          display: 'flex',
                          flexDirection: 'column',
                          gap: 6,
                        }}
                      >
                        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 6 }}>
                          <div style={{ display: 'flex', alignItems: 'center', gap: 5, minWidth: 0 }}>
                            <Award size={13} color={tierColor} style={{ flexShrink: 0 }} />
                            <span style={{ fontSize: 10.5, fontWeight: 800, color: tierColor }}>
                              {repLabel}
                            </span>
                            <span style={{ fontSize: 10, fontWeight: 700, color: '#e2e8f0' }}>
                              {repScore.toFixed(1)}%
                            </span>
                          </div>
                          {repBonusPct > 0 ? (
                            <span
                              style={{
                                fontSize: 9.5,
                                fontWeight: 800,
                                padding: '2px 6px',
                                borderRadius: 5,
                                backgroundColor: repEligibleLive ? `${tierColor}22` : 'rgba(239, 68, 68, 0.16)',
                                color: repEligibleLive ? tierColor : '#f87171',
                                border: `1px solid ${repEligibleLive ? `${tierColor}44` : 'rgba(239, 68, 68, 0.35)'}`,
                                whiteSpace: 'nowrap',
                              }}
                            >
                              {repEligibleLive ? `Bonus +${repBonusPct}% NC & XP` : 'Bonus Hangus'}
                            </span>
                          ) : (
                            <span style={{ fontSize: 9.5, fontWeight: 700, color: '#94a3b8' }}>
                              Target 20% (+5%)
                            </span>
                          )}
                        </div>

                        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8, fontSize: 9.5, color: '#94a3b8' }}>
                          {telemetry.company_rep_source_name ? (
                            <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
                              Asal: <strong style={{ color: '#cbd5e1' }}>{telemetry.company_rep_source_name}</strong> ({(telemetry.company_rep_source_score || 0).toFixed(1)}%)
                            </span>
                          ) : <span />}
                          {telemetry.company_rep_dest_name ? (
                            <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap', textAlign: 'right' }}>
                              Tujuan: <strong style={{ color: '#cbd5e1' }}>{telemetry.company_rep_dest_name}</strong> ({(telemetry.company_rep_dest_score || 0).toFixed(1)}%)
                            </span>
                          ) : null}
                        </div>

                        <div style={{ fontSize: 9, color: repEligibleLive ? '#64748b' : '#fca5a5' }}>
                          {repEligibleLive
                            ? 'Jaga kerusakan kargo <= 3% dan Real Miles untuk bonus mitra.'
                            : accumCargoDmg > 3.0
                            ? `Kerusakan kargo ${accumCargoDmg.toFixed(1)}% melewati batas 3% untuk bonus mitra.`
                            : 'Kecepatan melewati batas Real Miles, bonus mitra tidak aktif.'}
                        </div>
                      </div>
                    );
                  })()}
                </div>

                {/* 2. Route Timeline & GPS Progress Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '13px 14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 10,
                  }}
                >
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                    <span
                      style={{
                        fontSize: 10,
                        fontWeight: 800,
                        color: '#38bdf8',
                        letterSpacing: '0.05em',
                      }}
                    >
                      RUTE & PROGRES NAVIGASI
                    </span>
                    <span className="tabular-nums" style={{ fontSize: 10.5, fontWeight: 800, color: '#34d399' }}>
                      {routeProgressPct.toFixed(0)}% Selesai
                    </span>
                  </div>

                  <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8 }}>
                    <div style={{ minWidth: 0, flex: 1 }}>
                      <div style={{ fontSize: 9, color: '#34d399', fontWeight: 800 }}>KOTA ASAL</div>
                      <div
                        style={{
                          fontSize: 13.5,
                          fontWeight: 800,
                          color: '#ffffff',
                          whiteSpace: 'nowrap',
                          overflow: 'hidden',
                          textOverflow: 'ellipsis',
                        }}
                      >
                        {telemetry.city_src || 'Asal'}
                      </div>
                      <div
                        style={{
                          fontSize: 10.5,
                          color: '#94a3b8',
                          whiteSpace: 'nowrap',
                          overflow: 'hidden',
                          textOverflow: 'ellipsis',
                        }}
                      >
                        {telemetry.company_src || 'Depot'}
                      </div>
                    </div>

                    <ArrowRight size={17} color="#fbbf24" style={{ flexShrink: 0 }} />

                    <div style={{ minWidth: 0, flex: 1, textAlign: 'right' }}>
                      <div style={{ fontSize: 9, color: '#fbbf24', fontWeight: 800 }}>KOTA TUJUAN</div>
                      <div
                        style={{
                          fontSize: 13.5,
                          fontWeight: 800,
                          color: '#ffffff',
                          whiteSpace: 'nowrap',
                          overflow: 'hidden',
                          textOverflow: 'ellipsis',
                        }}
                      >
                        {telemetry.city_dst || 'Tujuan'}
                      </div>
                      <div
                        style={{
                          fontSize: 10.5,
                          color: '#94a3b8',
                          whiteSpace: 'nowrap',
                          overflow: 'hidden',
                          textOverflow: 'ellipsis',
                        }}
                      >
                        {telemetry.company_dst || 'Terminal'}
                      </div>
                    </div>
                  </div>

                  {/* Live Speed Cooldown Warning Banner (20s Race Miles / 10s Invalid) */}
                  {(isInGraceInvalid || isInGraceRace) && (
                    <div
                      className="tabular-nums"
                      style={{
                        backgroundColor: isInGraceInvalid
                          ? 'rgba(239, 68, 68, 0.2)'
                          : 'rgba(245, 158, 11, 0.18)',
                        border: isInGraceInvalid
                          ? '1px solid rgba(248, 113, 113, 0.5)'
                          : '1px solid rgba(251, 191, 36, 0.45)',
                        borderRadius: 10,
                        padding: '7px 10px',
                        display: 'flex',
                        justifyContent: 'space-between',
                        alignItems: 'center',
                        fontSize: 10.5,
                        color: isInGraceInvalid ? '#fca5a5' : '#fde047',
                        fontWeight: 700,
                      }}
                    >
                      <span>
                        {isInGraceInvalid
                          ? `Melebihi ${invalidSpeedLimit} km/h, turunkan kecepatan:`
                          : `Di atas ${realMilesSpeedLimit} km/h, sisa toleransi:`}
                      </span>
                      <span style={{ fontSize: 12.5, fontWeight: 900 }}>
                        {isInGraceInvalid
                          ? `${Math.max(0, invalidGraceLimit - invalidSec).toFixed(1)}s`
                          : `${Math.max(0, speedGraceLimit - overspeedSec).toFixed(1)}s`}
                      </span>
                    </div>
                  )}

                  {/* Coach Multi-Stop Timeline & Passenger Satisfaction */}
                  {isCoach && (
                    <div style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
                      {/* Satisfaction & Comfort Strip */}
                      <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 6 }}>
                        <div
                          style={{
                            backgroundColor: 'var(--surface-card-elevated)',
                            borderRadius: 9,
                            padding: '6px 8px',
                          }}
                        >
                          <div style={{ fontSize: 8.5, color: '#94a3b8', fontWeight: 700 }}>
                            KEPUASAN PENUMPANG
                          </div>
                          <div
                            className="tabular-nums"
                            style={{
                              fontSize: 13,
                              fontWeight: 900,
                              color:
                                coachSatisfaction >= 80
                                  ? '#34d399'
                                  : coachSatisfaction >= 60
                                  ? '#fbbf24'
                                  : '#f87171',
                              marginTop: 1,
                            }}
                          >
                            {coachSatisfaction.toFixed(1)}%
                          </div>
                          <div
                            style={{
                              width: '100%',
                              height: 4,
                              borderRadius: 2,
                              backgroundColor: 'rgba(15, 23, 42, 0.9)',
                              marginTop: 4,
                              overflow: 'hidden',
                            }}
                          >
                            <div
                              style={{
                                width: `${Math.min(100, Math.max(0, coachSatisfaction))}%`,
                                height: '100%',
                                backgroundColor:
                                  coachSatisfaction >= 80
                                    ? '#34d399'
                                    : coachSatisfaction >= 60
                                    ? '#fbbf24'
                                    : '#f87171',
                              }}
                            />
                          </div>
                        </div>

                        <div
                          style={{
                            backgroundColor: 'var(--surface-card-elevated)',
                            borderRadius: 9,
                            padding: '6px 8px',
                          }}
                        >
                          <div style={{ fontSize: 8.5, color: '#94a3b8', fontWeight: 700 }}>
                            KENYAMANAN BERKENDARA
                          </div>
                          <div
                            className="tabular-nums"
                            style={{
                              fontSize: 13,
                              fontWeight: 900,
                              color:
                                comfortScore >= 85
                                  ? '#34d399'
                                  : comfortScore >= 65
                                  ? '#fbbf24'
                                  : '#f87171',
                              marginTop: 1,
                            }}
                          >
                            {Math.round(comfortScore)}/100
                          </div>
                          <div style={{ fontSize: 8.5, color: '#64748b', marginTop: 2 }}>
                            Rem: {telemetry.harsh_braking_count || 0} • Belok: {telemetry.sharp_turn_count || 0}
                          </div>
                        </div>
                      </div>

                      {/* Stops Timeline */}
                      {coachStops.length > 0 && (
                        <div
                          style={{
                            backgroundColor: 'var(--surface-card-elevated)',
                            borderRadius: 10,
                            padding: '8px 10px',
                            display: 'flex',
                            flexDirection: 'column',
                            gap: 5,
                          }}
                        >
                          <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 9, color: '#38bdf8', fontWeight: 800 }}>
                            <span>JADWAL HALTE ({Math.min((telemetry.coach_current_stage || 0) + 1, telemetry.coach_stages_count || coachStops.length)}/{telemetry.coach_stages_count || Math.max(1, coachStops.length - 1)})</span>
                            <span>{telemetry.coach_total_passengers || 0} PAX</span>
                          </div>
                          {coachStops.map((st) => {
                            const curStage = telemetry.coach_current_stage || 0;
                            const isDone = st.progressive <= curStage && Boolean(st.realTimeEnd || st.progressive === 0);
                            const isTarget = st.progressive === curStage + 1;
                            const dotColor = isDone ? '#34d399' : isTarget ? '#fbbf24' : '#475569';
                            return (
                              <div
                                key={`${st.progressive}-${st.name}`}
                                style={{
                                  display: 'flex',
                                  alignItems: 'center',
                                  justifyContent: 'space-between',
                                  fontSize: 10,
                                  color: isTarget ? '#ffffff' : isDone ? '#cbd5e1' : '#64748b',
                                  fontWeight: isTarget ? 700 : 500,
                                }}
                              >
                                <div style={{ display: 'flex', alignItems: 'center', gap: 6, minWidth: 0 }}>
                                  <span
                                    style={{
                                      width: 7,
                                      height: 7,
                                      borderRadius: 4,
                                      backgroundColor: dotColor,
                                      flexShrink: 0,
                                    }}
                                  />
                                  <span style={{ whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>
                                    {st.name}
                                  </span>
                                </div>
                                <div className="tabular-nums" style={{ display: 'flex', alignItems: 'center', gap: 5, flexShrink: 0 }}>
                                  <span style={{ fontSize: 9, color: '#94a3b8' }}>
                                    {st.passengersIn > 0 ? `+${st.passengersIn}` : ''}
                                    {st.passengersOut > 0 ? ` -${st.passengersOut}` : ''}
                                  </span>
                                  {st.progressive > 0 && isDone && (
                                    <span
                                      style={{
                                        fontSize: 8,
                                        fontWeight: 800,
                                        padding: '1px 4px',
                                        borderRadius: 4,
                                        backgroundColor:
                                          (st.delayMinutes || 0) > 0
                                            ? 'rgba(239, 68, 68, 0.2)'
                                            : 'rgba(52, 211, 153, 0.18)',
                                        color: (st.delayMinutes || 0) > 0 ? '#f87171' : '#34d399',
                                      }}
                                    >
                                      {(st.delayMinutes || 0) > 0 ? `+${st.delayMinutes}m` : 'TEPAT WAKTU'}
                                    </span>
                                  )}
                                </div>
                              </div>
                            );
                          })}
                        </div>
                      )}
                    </div>
                  )}

                  {/* Road Trip Driving Comfort Strip */}
                  {isCar && (
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 10,
                        padding: '7px 10px',
                        display: 'flex',
                        justifyContent: 'space-between',
                        alignItems: 'center',
                      }}
                    >
                      <div>
                        <div style={{ fontSize: 8.5, color: '#94a3b8', fontWeight: 700 }}>
                          KENYAMANAN BERKENDARA
                        </div>
                        <div style={{ fontSize: 9, color: '#64748b', marginTop: 1 }}>
                          Rem keras: {telemetry.harsh_braking_count || 0} • Belok tajam: {telemetry.sharp_turn_count || 0}
                        </div>
                      </div>
                      <span
                        className="tabular-nums"
                        style={{
                          fontSize: 13.5,
                          fontWeight: 900,
                          color:
                            comfortScore >= 85
                              ? '#34d399'
                              : comfortScore >= 65
                              ? '#fbbf24'
                              : '#f87171',
                        }}
                      >
                        {Math.round(comfortScore)}/100
                      </span>
                    </div>
                  )}

                  {/* Progress Bar & Distance Trio */}
                  <div style={{ display: 'flex', flexDirection: 'column', gap: 5 }}>
                    <div
                      style={{
                        width: '100%',
                        height: 7,
                        borderRadius: 4,
                        backgroundColor: 'rgba(15, 23, 42, 0.9)',
                        overflow: 'hidden',
                      }}
                    >
                      <div
                        style={{
                          width: `${routeProgressPct}%`,
                          height: '100%',
                          borderRadius: 4,
                          background: 'linear-gradient(90deg, #fbbf24 0%, #34d399 100%)',
                        }}
                      />
                    </div>
                    <div
                      className="tabular-nums"
                      style={{
                        display: 'grid',
                        gridTemplateColumns: 'repeat(3, 1fr)',
                        gap: 6,
                        marginTop: 2,
                      }}
                    >
                      <div
                        style={{
                          backgroundColor: 'var(--surface-card-elevated)',
                          borderRadius: 8,
                          padding: '5px 7px',
                        }}
                      >
                        <div style={{ fontSize: 8.5, color: '#94a3b8' }}>DITEMPUH</div>
                        <div style={{ fontSize: 11, fontWeight: 800, color: '#ffffff' }}>
                          {Math.round(drivenKm).toLocaleString('id-ID')} km
                        </div>
                      </div>
                      <div
                        style={{
                          backgroundColor: 'var(--surface-card-elevated)',
                          borderRadius: 8,
                          padding: '5px 7px',
                        }}
                      >
                        <div style={{ fontSize: 8.5, color: '#94a3b8' }}>SISA GPS</div>
                        <div style={{ fontSize: 11, fontWeight: 800, color: '#fbbf24' }}>
                          {Math.round(navRemainKm).toLocaleString('id-ID')} km
                        </div>
                      </div>
                      <div
                        style={{
                          backgroundColor: 'var(--surface-card-elevated)',
                          borderRadius: 8,
                          padding: '5px 7px',
                        }}
                      >
                        <div style={{ fontSize: 8.5, color: '#94a3b8' }}>RENCANA</div>
                        <div style={{ fontSize: 11, fontWeight: 800, color: '#38bdf8' }}>
                          {Math.round(plannedKm).toLocaleString('id-ID')} km
                        </div>
                      </div>
                    </div>
                  </div>
                </div>

                {/* 3. Trip Logbook, Speed Classification & Cumulative Damage Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '13px 14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 9,
                  }}
                >
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                    <span
                      style={{
                        fontSize: 10,
                        fontWeight: 800,
                        color: '#c084fc',
                        letterSpacing: '0.05em',
                      }}
                    >
                      KECEPATAN & KERUSAKAN
                    </span>
                    <span
                      style={{
                        fontSize: 9,
                        fontWeight: 800,
                        padding: '2px 7px',
                        borderRadius: 6,
                        backgroundColor: isInvalidSpeed
                          ? 'rgba(239, 68, 68, 0.22)'
                          : isRaceMiles
                          ? 'rgba(251, 191, 36, 0.18)'
                          : 'rgba(52, 211, 153, 0.16)',
                        color: isInvalidSpeed ? '#f87171' : isRaceMiles ? '#fbbf24' : '#34d399',
                      }}
                    >
                      {isInvalidSpeed
                        ? `INVALID (>${invalidSpeedLimit} km/h)`
                        : isRaceMiles
                        ? `${isCoach ? 'COACHES ' : ''}RACE MILES (>${realMilesSpeedLimit} km/h)`
                        : `${isCoach ? 'COACHES ' : ''}REAL MILES (≤${realMilesSpeedLimit} km/h)`}
                    </span>
                  </div>

                  {/* 3 Cumulative Damage Pills with VTC Penalty Threshold Hints */}
                  <div style={{ display: 'grid', gridTemplateColumns: 'repeat(3, 1fr)', gap: 6 }}>
                    {[
                      { label: 'KARGO', val: accumCargoDmg, limit: 6 },
                      { label: 'TRUK', val: accumTruckDmg, limit: 11 },
                      { label: 'TRAILER', val: accumTrailerDmg, limit: 8 },
                    ].map((d) => {
                      const overLimit = d.val >= d.limit;
                      const warnLimit = !overLimit && d.val >= d.limit * 0.6;
                      const color = overLimit ? '#f87171' : warnLimit ? '#fbbf24' : '#34d399';
                      return (
                        <div
                          key={d.label}
                          style={{
                            backgroundColor: 'var(--surface-card-elevated)',
                            borderRadius: 9,
                            padding: '6px 7px',
                            textAlign: 'center',
                            border: overLimit ? '1px solid rgba(248, 113, 113, 0.35)' : '1px solid transparent',
                          }}
                        >
                          <div style={{ fontSize: 8.5, color: '#94a3b8', fontWeight: 700 }}>{d.label}</div>
                          <div
                            className="tabular-nums"
                            style={{
                              fontSize: 12.5,
                              fontWeight: 800,
                              color,
                              marginTop: 1,
                            }}
                          >
                            {d.val.toFixed(1)}%
                          </div>
                          <div style={{ fontSize: 8, color: '#64748b' }}>Batas &lt;{d.limit}%</div>
                        </div>
                      );
                    })}
                  </div>

                  {/* Trip Telemetry Metrics */}
                  <div
                    className="tabular-nums"
                    style={{
                      display: 'grid',
                      gridTemplateColumns: 'repeat(3, 1fr)',
                      gap: 6,
                      fontSize: 10.5,
                    }}
                  >
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '6px 8px',
                      }}
                    >
                      <div style={{ fontSize: 8.5, color: '#94a3b8' }}>BBM TERPAKAI</div>
                      <div style={{ fontWeight: 800, color: '#ffffff', marginTop: 1 }}>
                        {fuelUsedL.toFixed(1)} L
                      </div>
                      <div style={{ fontSize: 8, color: '#64748b' }}>
                        {avgLPer100Km > 0 ? `${avgLPer100Km.toFixed(1)} L/100km` : 'Menghitung...'}
                      </div>
                    </div>
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '6px 8px',
                      }}
                    >
                      <div style={{ fontSize: 8.5, color: '#94a3b8' }}>KECEPATAN MAKS</div>
                      <div
                        style={{
                          fontWeight: 800,
                          color: isInvalidSpeed || isRaceMiles ? '#f87171' : '#ffffff',
                          marginTop: 1,
                        }}
                      >
                        {topSpeedKmh} km/h {isAts ? `(${Math.round(topSpeedKmh / 1.609344)} mph)` : ''}
                      </div>
                      <div style={{ fontSize: 8, color: '#64748b' }}>
                        Melebihi batas: {Math.round(telemetry.hardcore_speeding_seconds || 0)} dtk
                      </div>
                    </div>
                    <div
                      style={{
                        backgroundColor: 'var(--surface-card-elevated)',
                        borderRadius: 9,
                        padding: '6px 8px',
                      }}
                    >
                      <div style={{ fontSize: 8.5, color: '#94a3b8' }}>TILANG POLISI</div>
                      <div
                        style={{
                          fontWeight: 800,
                          color: (telemetry.job_fines_count || 0) > 0 ? '#fbbf24' : '#34d399',
                          marginTop: 1,
                        }}
                      >
                        {telemetry.job_fines_count || 0}x Tilang
                      </div>
                      <div style={{ fontSize: 8, color: '#64748b' }}>Selama Rute</div>
                    </div>
                  </div>

                  {/* Hardcore Live Checklist */}
                  <div
                    style={{
                      display: 'flex',
                      flexDirection: 'column',
                      gap: 5,
                      paddingTop: 7,
                      borderTop: '1px solid var(--border-subtle)',
                    }}
                  >
                    <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: 10.5 }}>
                      <div style={{ display: 'flex', alignItems: 'center', gap: 5 }}>
                        {hcDisqualified ? (
                          <ShieldAlert size={13} color="#f87171" />
                        ) : (
                          <ShieldCheck size={13} color="#34d399" />
                        )}
                        <span style={{ color: '#cbd5e1', fontWeight: 700 }}>Kelayakan Bonus Hardcore</span>
                      </div>
                      <span
                        style={{
                          fontSize: 10,
                          fontWeight: 800,
                          color: hcDisqualified ? '#f87171' : '#34d399',
                        }}
                      >
                        {hcDisqualified ? 'GUGUR' : 'MEMENUHI (Hingga +100% NC)'}
                      </span>
                    </div>

                    <div
                      className="tabular-nums"
                      style={{
                        display: 'grid',
                        gridTemplateColumns: '1fr 1fr',
                        gap: 4,
                        fontSize: 9.5,
                        color: '#94a3b8',
                      }}
                    >
                      <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
                        {plannedKm >= 250 || drivenKm >= 250 ? (
                          <CheckCircle2 size={11} color="#34d399" />
                        ) : (
                          <AlertTriangle size={11} color="#fbbf24" />
                        )}
                        <span>Jarak Rute ≥ 250 km</span>
                      </div>
                      <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
                        {allCvarsOk ? (
                          <CheckCircle2 size={11} color="#34d399" />
                        ) : (
                          <AlertTriangle size={11} color="#fbbf24" />
                        )}
                        <span>Pengaturan ({passedCvars}/{totalRequiredCvars})</span>
                      </div>
                      <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
                        {(!telemetry.hardcore_auto_park_used || isCoach || isCar) && !telemetry.hardcore_warp_detected ? (
                          <CheckCircle2 size={11} color="#34d399" />
                        ) : (
                          <XCircle size={11} color="#f87171" />
                        )}
                        <span>{isCoach ? 'Kepuasan ≥ 60% & Tanpa Warp' : isCar ? 'Tanpa Warp' : 'Tanpa Auto Park / Warp'}</span>
                      </div>
                      <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
                        {!isRaceMiles && !isInvalidSpeed ? (
                          <CheckCircle2 size={11} color="#34d399" />
                        ) : (
                          <AlertTriangle size={11} color="#fbbf24" />
                        )}
                        <span>Real Miles (≤{realMilesSpeedLimit} km/h)</span>
                      </div>
                    </div>

                    {hcDisqualified && (
                      <div
                        style={{
                          backgroundColor: 'rgba(239, 68, 68, 0.12)',
                          border: '1px solid rgba(239, 68, 68, 0.3)',
                          borderRadius: 6,
                          padding: '4px 8px',
                          fontSize: 9,
                          color: '#fca5a5',
                          display: 'flex',
                          alignItems: 'center',
                          gap: 5,
                        }}
                      >
                        <AlertTriangle size={12} color="#f87171" style={{ flexShrink: 0 }} />
                        <span>
                          {telemetry.hardcore_disqualify_reason ||
                            (telemetry.hardcore_eligible_at_start === false
                              ? 'Pengaturan awal tidak memenuhi syarat Hardcore'
                              : isInvalidSpeed
                              ? `Kecepatan melebihi batas Real Miles (${realMilesSpeedLimit} km/h)`
                              : 'Tidak memenuhi syarat Hardcore')}
                        </span>
                      </div>
                    )}
                  </div>
                </div>
              </>
            )
          ) : (
            /* ============================================================
             * TAB 2: SLIP PAYCHECK TERAKHIR & 5-STAR DELIVERY BREAKDOWN
             * ============================================================ */
            !hasReceipt ? (
              <div
                style={{
                  backgroundColor: 'var(--surface-card)',
                  borderRadius: 18,
                  border: '1px solid var(--border-subtle)',
                  padding: '26px 16px',
                  display: 'flex',
                  flexDirection: 'column',
                  alignItems: 'center',
                  textAlign: 'center',
                  gap: 10,
                  marginTop: 6,
                }}
              >
                <Receipt size={32} color="#94a3b8" />
                <div style={{ fontSize: 14, fontWeight: 800, color: '#ffffff' }}>
                  Belum Ada Slip Gaji
                </div>
                <p style={{ fontSize: 11.5, color: '#94a3b8', lineHeight: 1.4, margin: 0 }}>
                  Selesaikan satu perjalanan di sesi ini untuk melihat rincian gaji, penilaian Hardcore, biaya servis, dan pajak.
                </p>
              </div>
            ) : (
              <>
                {/* 1. Financial Paystub Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 10,
                  }}
                >
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                      <Sparkles size={13} color="#fbbf24" />
                      <span
                        style={{
                          fontSize: 10,
                          fontWeight: 800,
                          color: '#fbbf24',
                          letterSpacing: '0.05em',
                        }}
                      >
                        SLIP GAJI #{telemetry.last_receipt_job_id || '-'}
                      </span>
                    </div>
                    <span
                      className="tabular-nums"
                      style={{
                        fontSize: 10,
                        fontWeight: 800,
                        color: '#34d399',
                        backgroundColor: 'rgba(52, 211, 153, 0.16)',
                        padding: '2px 7px',
                        borderRadius: 6,
                      }}
                    >
                      +{Math.round(telemetry.last_receipt_xp || 0)} EXP
                    </span>
                  </div>

                  <div>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                      <div style={{ fontSize: 14.5, fontWeight: 800, color: '#ffffff' }}>
                        Tugas Selesai ({telemetry.last_receipt_game_mode || telemetry.server_mode || 'Singleplayer'})
                      </div>
                      {telemetry.last_receipt_job_category === 'coach' && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 800,
                            padding: '1px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(16, 185, 129, 0.2)',
                            color: '#34d399',
                          }}
                        >
                          COACH
                        </span>
                      )}
                      {telemetry.last_receipt_job_category === 'car' && (
                        <span
                          style={{
                            fontSize: 9,
                            fontWeight: 800,
                            padding: '1px 6px',
                            borderRadius: 5,
                            backgroundColor: 'rgba(245, 158, 11, 0.2)',
                            color: '#fbbf24',
                          }}
                        >
                          ROAD TRIP
                        </span>
                      )}
                    </div>
                    <div className="tabular-nums" style={{ fontSize: 11, color: '#94a3b8', marginTop: 2 }}>
                      Jarak Tempuh: {Math.round(telemetry.last_receipt_distance_km || 0).toLocaleString('id-ID')} km
                      {telemetry.last_receipt_job_category === 'coach' &&
                        ` • ${telemetry.last_receipt_total_passengers || 0} Pax • Kepuasan ${(telemetry.last_receipt_passenger_satisfaction || 0).toFixed(1)}%`}
                    </div>
                  </div>

                  {/* Net Income Highlight */}
                  <div
                    style={{
                      backgroundColor: 'var(--surface-card-elevated)',
                      borderRadius: 12,
                      padding: '10px 12px',
                      border: '1px solid rgba(250, 204, 21, 0.25)',
                      display: 'flex',
                      justifyContent: 'space-between',
                      alignItems: 'center',
                    }}
                  >
                    <span style={{ fontSize: 11, fontWeight: 700, color: '#fde68a' }}>PENDAPATAN BERSIH</span>
                    <span className="tabular-nums" style={{ fontSize: 18, fontWeight: 900, color: '#fde047' }}>
                      +{(telemetry.last_receipt_revenue_nc || 0).toLocaleString('id-ID', {
                        minimumFractionDigits: 0,
                        maximumFractionDigits: 2,
                      })}{' '}
                      NC
                    </span>
                  </div>

                  {/* Financial Breakdown */}
                  <div
                    className="tabular-nums"
                    style={{
                      display: 'flex',
                      flexDirection: 'column',
                      gap: 6,
                      fontSize: 11,
                      paddingTop: 4,
                    }}
                  >
                    {[
                      {
                        label: 'Upah Dasar',
                        val: telemetry.last_receipt_base_nc || 0,
                        positive: true,
                      },
                      {
                        label: 'Bonus Server Multiplayer',
                        val: telemetry.last_receipt_mp_bonus_nc || 0,
                        positive: true,
                      },
                      {
                        label: 'Bonus Hardcore',
                        val: telemetry.last_receipt_hardcore_nc || 0,
                        positive: true,
                      },
                      {
                        label: 'Bonus Nismara+ & Voucher',
                        val: telemetry.last_receipt_nplus_nc || 0,
                        positive: true,
                      },
                      {
                        label: 'Potongan Servis & BBM',
                        val: -(telemetry.last_receipt_cost_nc || 0),
                        positive: false,
                      },
                      {
                        label: 'Potongan Pajak VTC',
                        val: -(telemetry.last_receipt_tax_nc || 0),
                        positive: false,
                      },
                    ].map((item) => (
                      <div
                        key={item.label}
                        style={{
                          display: 'flex',
                          justifyContent: 'space-between',
                          color: '#cbd5e1',
                        }}
                      >
                        <span>{item.label}</span>
                        <span
                          style={{
                            fontWeight: 700,
                            color:
                              item.val === 0
                                ? '#64748b'
                                : item.positive
                                ? '#34d399'
                                : '#f87171',
                          }}
                        >
                          {item.val >= 0 ? '+' : ''}
                          {item.val.toLocaleString('id-ID', {
                            minimumFractionDigits: 0,
                            maximumFractionDigits: 2,
                          })}{' '}
                          NC
                        </span>
                      </div>
                    ))}
                  </div>

                  {/* Penalty Summary Row */}
                  <div
                    style={{
                      display: 'flex',
                      justifyContent: 'space-between',
                      alignItems: 'center',
                      paddingTop: 8,
                      borderTop: '1px solid var(--border-subtle)',
                      fontSize: 11,
                    }}
                  >
                    <span style={{ color: '#94a3b8' }}>Poin Penalti Pengiriman</span>
                    <span
                      className="tabular-nums"
                      style={{
                        fontWeight: 800,
                        color:
                          (telemetry.last_receipt_penalty_pts || 0) > 0
                            ? '#f87171'
                            : '#34d399',
                      }}
                    >
                      {(telemetry.last_receipt_penalty_pts || 0) > 0
                        ? `+${telemetry.last_receipt_penalty_pts} Poin Penalti`
                        : '0 Poin (Bersih)'}
                    </span>
                  </div>
                </div>

                {/* 2. Hardcore 5-Star Evaluation Breakdown Card */}
                <div
                  style={{
                    backgroundColor: 'var(--surface-card)',
                    borderRadius: 16,
                    border: '1px solid var(--border-subtle)',
                    padding: '13px 14px',
                    display: 'flex',
                    flexDirection: 'column',
                    gap: 9,
                  }}
                >
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
                      <Award size={14} color="#fbbf24" />
                      <span style={{ fontSize: 10, fontWeight: 800, color: '#fbbf24', letterSpacing: '0.05em' }}>
                        EVALUASI BINTANG & HARDCORE
                      </span>
                    </div>
                    <span
                      className="tabular-nums"
                      style={{
                        fontSize: 10,
                        fontWeight: 800,
                        color: telemetry.last_receipt_is_hardcore ? '#34d399' : '#94a3b8',
                      }}
                    >
                      {Number(telemetry.last_receipt_stars_total || 0).toFixed(2).replace(/\.?0+$/, '')}/5 ★ ({telemetry.last_receipt_hardcore_points || 0} Poin HC)
                    </span>
                  </div>

                  {telemetry.last_receipt_disqualify_reason && (
                    <div
                      style={{
                        backgroundColor: 'rgba(239, 68, 68, 0.14)',
                        border: '1px solid rgba(239, 68, 68, 0.3)',
                        borderRadius: 9,
                        padding: '7px 9px',
                        fontSize: 10.5,
                        color: '#fca5a5',
                      }}
                    >
                      Catatan: {telemetry.last_receipt_disqualify_reason}
                    </div>
                  )}

                  <div className="tabular-nums" style={{ display: 'flex', flexDirection: 'column', gap: 5, fontSize: 11 }}>
                    {[
                      { label: 'Jarak Tempuh Rute', stars: telemetry.last_receipt_stars_distance || 0 },
                      {
                        label:
                          telemetry.last_receipt_job_category === 'coach'
                            ? 'Layanan & Kenyamanan'
                            : telemetry.last_receipt_job_category === 'car'
                            ? 'Kenyamanan Berkendara'
                            : 'Berat Kargo',
                        stars: telemetry.last_receipt_stars_mass || 0,
                      },
                      {
                        label:
                          telemetry.last_receipt_job_category === 'coach'
                            ? 'Kondisi Bus'
                            : telemetry.last_receipt_job_category === 'car'
                            ? 'Kondisi Mobil & Paket'
                            : 'Kondisi Truk & Kargo',
                        stars: telemetry.last_receipt_stars_damage || 0,
                      },
                      { label: 'Efisiensi Bahan Bakar', stars: telemetry.last_receipt_stars_fuel || 0 },
                      { label: 'Kepatuhan Lalu Lintas', stars: telemetry.last_receipt_stars_fines || 0 },
                    ].map((row) => (
                      <div
                        key={row.label}
                        style={{
                          display: 'flex',
                          justifyContent: 'space-between',
                          alignItems: 'center',
                          backgroundColor: 'var(--surface-card-elevated)',
                          padding: '6px 9px',
                          borderRadius: 8,
                        }}
                      >
                        <span style={{ color: '#cbd5e1', fontSize: 10.5 }}>{row.label}</span>
                        <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
                          <div style={{ display: 'flex', alignItems: 'center', gap: 2 }}>
                            {[1, 2, 3, 4, 5].map((idx) => (
                              <Star
                                key={idx}
                                size={11}
                                fill={idx <= Math.round(row.stars) ? '#fbbf24' : 'transparent'}
                                color={idx <= Math.round(row.stars) ? '#fbbf24' : '#475569'}
                              />
                            ))}
                          </div>
                          <span style={{ fontSize: 9.5, color: '#94a3b8', fontWeight: 700, minWidth: 22, textAlign: 'right' }}>
                            {Number(row.stars || 0).toFixed(2).replace(/\.?0+$/, '')}
                          </span>
                        </div>
                      </div>
                    ))}
                  </div>
                </div>
              </>
            )
          )}
        </div>
      </div>
    </div>
  );
};
