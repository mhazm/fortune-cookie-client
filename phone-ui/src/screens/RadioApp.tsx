import React from 'react';
import { TelemetryData } from '../types/telemetry';
import { Radio, Mic, Volume2, Headphones, Users } from 'lucide-react';

interface Props {
  telemetry: TelemetryData;
  onBack: () => void;
  onRadioCommand: (command: Record<string, unknown>) => void;
  onCapturePtt: () => void;
  onCaptureController: () => void;
  onCancelPtt: () => void;
  onResetPtt: () => void;
}

const CHANNELS = ['Global', 'Convoy'] as const;

export const RadioApp: React.FC<Props> = ({
  telemetry,
  onBack,
  onRadioCommand,
  onCapturePtt,
  onCaptureController,
  onCancelPtt,
  onResetPtt,
}) => {
  const running = Boolean(telemetry.radio_running);
  const connected = Boolean(telemetry.radio_connected);
  const transmitting = Boolean(telemetry.radio_transmitting);
  const volume = Math.round((telemetry.radio_volume ?? 0.5) * 100);
  const channel = telemetry.radio_channel || 'Global';
  const speakers = telemetry.radio_speakers || '';
  const inputDevices = telemetry.radio_input_devices || [];
  const outputDevices = telemetry.radio_output_devices || [];
  const inputDevice = telemetry.radio_input_device || '';
  const outputDevice = telemetry.radio_output_device || '';
  const pttLabel = telemetry.radio_ptt_label || 'V';
  const pttController = telemetry.radio_ptt_controller_label || '';

  const cardStyle: React.CSSProperties = {
    backgroundColor: 'rgba(20, 30, 52, 0.75)',
    borderRadius: 14,
    border: '1px solid rgba(255,255,255,0.08)',
    padding: '10px 12px',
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
  const selectStyle: React.CSSProperties = {
    width: '100%',
    backgroundColor: 'rgba(2, 6, 23, 0.8)',
    color: '#e2e8f0',
    border: '1px solid rgba(255,255,255,0.12)',
    borderRadius: 10,
    padding: '7px 8px',
    fontSize: 11.5,
    outline: 'none',
  };
  const smallButtonStyle: React.CSSProperties = {
    border: '1px solid rgba(255,255,255,0.14)',
    borderRadius: 8,
    padding: '4px 9px',
    fontSize: 10.5,
    fontWeight: 700,
    color: '#e2e8f0',
    backgroundColor: 'rgba(56, 189, 248, 0.15)',
    cursor: 'pointer',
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
        gap: 12,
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
          paddingBottom: 10,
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
        <span style={{ fontSize: 13.5, fontWeight: 700, color: '#ffffff' }}>Radio</span>
        <span
          style={{
            width: 9,
            height: 9,
            borderRadius: 5,
            backgroundColor: transmitting ? '#f87171' : running && !connected ? '#fbbf24' : running ? '#34d399' : '#64748b',
            boxShadow: transmitting
              ? '0 0 10px rgba(248,113,113,0.9)'
              : running
              ? '0 0 8px rgba(52,211,153,0.8)'
              : 'none',
          }}
        />
      </div>

      {/* Scrollable Content (mengikuti aturan scroll-area agar kartu tidak terpotong di 350x758) */}
      <div data-scroll-container="true" className="scroll-area" style={{ flex: 1, minHeight: 0 }}>
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10, paddingBottom: 20 }}>
      {/* Status card */}
      <div
        style={{
          ...cardStyle,
          flexDirection: 'row',
          alignItems: 'center',
          justifyContent: 'space-between',
          border: transmitting
            ? '1px solid rgba(248,113,113,0.5)'
            : '1px solid rgba(255,255,255,0.08)',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
          <div
            style={{
              width: 38,
              height: 38,
              borderRadius: 12,
              background: 'linear-gradient(135deg, #38bdf8 0%, #0284c7 100%)',
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'center',
              color: '#fff',
            }}
          >
            <Radio size={20} />
          </div>
          <div>
            <div style={{ fontSize: 13, fontWeight: 700, color: '#ffffff' }}>
              {transmitting
                ? 'Sedang Bicara'
                : !running
                ? 'Radio Nonaktif'
                : connected
                ? 'Radio Aktif'
                : 'Menyambung ulang...'}
            </div>
            <div style={{ fontSize: 11, color: '#94a3b8' }}>
              Tahan <b style={{ color: '#e2e8f0' }}>{pttLabel}</b>
              {pttController ? ` atau ${pttController}` : ''} untuk bicara
            </div>
          </div>
        </div>
        <button
          onClick={() => onRadioCommand({ running: !running })}
          style={{
            border: 'none',
            borderRadius: 10,
            padding: '7px 10px',
            fontSize: 11,
            fontWeight: 700,
            cursor: 'pointer',
            color: '#fff',
            backgroundColor: running ? 'rgba(248,113,113,0.25)' : 'rgba(52,211,153,0.25)',
          }}
        >
          {running ? 'Matikan' : 'Nyalakan'}
        </button>
      </div>

      {/* Push-to-Talk bindings */}
      <div style={cardStyle}>
        <span style={labelStyle}>Push-to-Talk</span>
        {telemetry.radio_ptt_capture_active ? (
          <>
            <span style={{ fontSize: 12, color: '#fbbf24', fontWeight: 700 }}>
              Menunggu tombol baru...
            </span>
            <span style={{ fontSize: 10.5, color: '#94a3b8' }}>
              Tekan tombol keyboard, gamepad, atau steering wheel yang ingin dipakai. Esc untuk batal.
            </span>
            <button
              onClick={onCancelPtt}
              style={{ ...smallButtonStyle, backgroundColor: 'rgba(248,113,113,0.15)', color: '#fca5a5' }}
            >
              Batal
            </button>
          </>
        ) : (
          <>
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8 }}>
              <span style={{ fontSize: 12, color: '#e2e8f0', fontWeight: 600 }}>
                Keyboard: <b style={{ color: '#38bdf8' }}>{pttLabel}</b>
              </span>
              <button onClick={onCapturePtt} style={smallButtonStyle}>
                Ganti
              </button>
            </div>
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8 }}>
              <span style={{ fontSize: 12, color: '#e2e8f0', fontWeight: 600 }}>
                Controller: <b style={{ color: '#38bdf8' }}>{pttController || 'Belum diatur'}</b>
              </span>
              <button onClick={onCaptureController} style={smallButtonStyle}>
                Ganti
              </button>
            </div>
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 8 }}>
              <span style={{ fontSize: 10.5, color: '#64748b' }}>
                Tombol dipakai saat menahan untuk bicara.
              </span>
              <button
                onClick={onResetPtt}
                style={{ ...smallButtonStyle, backgroundColor: 'rgba(248,113,113,0.15)', color: '#fca5a5' }}
              >
                Reset
              </button>
            </div>
          </>
        )}
      </div>

      {/* Channel */}
      <div style={cardStyle}>
        <span style={labelStyle}>Channel</span>
        <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
          {CHANNELS.map((name) => (
            <button
              key={name}
              onClick={() => onRadioCommand({ channel: name })}
              style={{
                borderRadius: 10,
                padding: '9px 0',
                fontSize: 12,
                fontWeight: 700,
                cursor: 'pointer',
                color: channel === name ? '#020617' : '#cbd5e1',
                border: '1px solid rgba(255,255,255,0.12)',
                backgroundColor: channel === name ? '#38bdf8' : 'rgba(2,6,23,0.6)',
              }}
            >
              {name}
            </button>
          ))}
        </div>
      </div>

      {/* Volume */}
      <div style={cardStyle}>
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
          <span style={labelStyle}>
            <Volume2 size={11} style={{ verticalAlign: -2 }} /> Volume
          </span>
          <span style={{ fontSize: 12, fontWeight: 700, color: '#38bdf8' }}>{volume}%</span>
        </div>
        <input
          type="range"
          min={0}
          max={100}
          value={volume}
          onChange={(e) => onRadioCommand({ volume: Number(e.target.value) / 100 })}
          style={{ width: '100%', accentColor: '#38bdf8' }}
        />
      </div>

      {/* Devices */}
      <div style={cardStyle}>
        <span style={labelStyle}>
          <Mic size={11} style={{ verticalAlign: -2 }} /> Mikrofon
        </span>
        <select
          value={inputDevice}
          onChange={(e) => onRadioCommand({ inputDevice: e.target.value })}
          style={selectStyle}
        >
          <option value="">Default Sistem</option>
          {inputDevices.map((device) => (
            <option key={`in-${device}`} value={device}>
              {device}
            </option>
          ))}
        </select>

        <span style={{ ...labelStyle, marginTop: 4 }}>
          <Headphones size={11} style={{ verticalAlign: -2 }} /> Speaker
        </span>
        <select
          value={outputDevice}
          onChange={(e) => onRadioCommand({ outputDevice: e.target.value })}
          style={selectStyle}
        >
          <option value="">Default Sistem</option>
          {outputDevices.map((device) => (
            <option key={`out-${device}`} value={device}>
              {device}
            </option>
          ))}
        </select>
      </div>

      {/* Speakers */}
      <div style={cardStyle}>
        <span style={labelStyle}>
          <Users size={11} style={{ verticalAlign: -2 }} /> Sedang Bicara
        </span>
        <div
          style={{ fontSize: 12, color: '#e2e8f0', lineHeight: 1.5, minHeight: 36 }}
        >
          {speakers ? (
            speakers.split(',').map((name) => (
              <div key={name} style={{ display: 'flex', alignItems: 'center', gap: 6, padding: '2px 0' }}>
                <span
                  style={{
                    width: 6,
                    height: 6,
                    borderRadius: 3,
                    backgroundColor: '#34d399',
                    boxShadow: '0 0 6px rgba(52,211,153,0.8)',
                  }}
                />
                {name.trim()}
              </div>
            ))
          ) : (
            <span style={{ color: '#64748b', fontSize: 11.5 }}>
              Tidak ada yang sedang bicara di channel ini.
            </span>
          )}
        </div>
      </div>
        </div>
      </div>
    </div>
  );
};
