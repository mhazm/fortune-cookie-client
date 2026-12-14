import React, { useState, useEffect, useRef } from 'react';
import { useNismaraNative } from './hooks/useNismaraNative';
import { PhoneScreenState, PhoneAppId } from './types/telemetry';
import { StatusBar } from './components/ios/StatusBar';
import { DynamicIsland } from './components/ios/DynamicIsland';
import { HomeIndicator } from './components/ios/HomeIndicator';
import { LockScreen } from './screens/LockScreen';
import { HomeScreen } from './screens/HomeScreen';
import { DispatchApp } from './screens/DispatchApp';
import { NismaraIdApp } from './screens/NismaraIdApp';
import { GarageApp } from './screens/GarageApp';
import { TelemetryApp } from './screens/TelemetryApp';
import { PenaltyApp } from './screens/PenaltyApp';
import { RadioApp } from './screens/RadioApp';
import { StoringApp } from './screens/StoringApp';
import { SettingsApp } from './screens/SettingsApp';
import { WallpapersApp } from './screens/WallpapersApp';

const THEME_GRADIENTS: Record<string, string> = {
  ultramarine: 'linear-gradient(180deg, #1e3a8a 0%, #1e1b4b 40%, #020617 100%)',
  midnight: 'linear-gradient(180deg, #1e293b 0%, #0f172a 40%, #000000 100%)',
  cyberpunk: 'linear-gradient(180deg, #701a75 0%, #3b0764 40%, #020617 100%)',
  executive: 'linear-gradient(180deg, #78350f 0%, #292524 40%, #000000 100%)',
  sunset: 'linear-gradient(180deg, #881337 0%, #7c2d12 40%, #020617 100%)',
};

function resolveWallpaperStyle(spec: string | undefined, fallbackKey: string): React.CSSProperties {
  const clean = (spec || '').trim();
  if (!clean || clean.startsWith('preset:')) {
    const key = clean.startsWith('preset:') ? clean.slice(7) : fallbackKey;
    return {
      background: THEME_GRADIENTS[key] || THEME_GRADIENTS[fallbackKey] || THEME_GRADIENTS.ultramarine,
    };
  }
  const filename = clean.startsWith('file:') ? clean.slice(5) : clean;
  const safeName = encodeURIComponent(filename);
  return {
    backgroundImage: `linear-gradient(180deg, rgba(2,6,23,0.34) 0%, rgba(2,6,23,0.18) 45%, rgba(2,6,23,0.52) 100%), url("file:///wallpapers/${safeName}")`,
    backgroundSize: 'cover',
    backgroundPosition: 'center',
    backgroundRepeat: 'no-repeat',
    backgroundColor: '#020617',
  };
}

export const App: React.FC = () => {
  const { telemetry, lockPhone, unlockPhone, setRadioCommand, sendStoringCommand, startRadioPttCapture, startRadioControllerCapture, cancelRadioPttCapture, resetRadioPtt } = useNismaraNative();
  const [screenState, setScreenState] = useState<PhoneScreenState>('lock');
  const [activeApp, setActiveApp] = useState<PhoneAppId>('dispatch');
  const [localLockSpec, setLocalLockSpec] = useState<string>('preset:ultramarine');
  const [localHomeSpec, setLocalHomeSpec] = useState<string>('preset:midnight');
  const prevOpenSeqRef = useRef<number | undefined>(telemetry.overlay_open_seq);

  useEffect(() => {
    if (telemetry.lockscreen_wallpaper) {
      setLocalLockSpec(telemetry.lockscreen_wallpaper);
    }
  }, [telemetry.lockscreen_wallpaper]);

  useEffect(() => {
    if (telemetry.homescreen_wallpaper) {
      setLocalHomeSpec(telemetry.homescreen_wallpaper);
    }
  }, [telemetry.homescreen_wallpaper]);

  // Honor auto_lock_on_close when Companion Phone is reopened
  useEffect(() => {
    const seq = telemetry.overlay_open_seq;
    if (seq !== undefined && prevOpenSeqRef.current !== undefined && seq !== prevOpenSeqRef.current) {
      if (telemetry.auto_lock_on_close !== false) {
        setScreenState('lock');
      }
    }
    prevOpenSeqRef.current = seq;
  }, [telemetry.overlay_open_seq, telemetry.auto_lock_on_close]);

  const handleUnlock = () => {
    setScreenState('home');
    unlockPhone();
  };

  const handleLock = () => {
    setScreenState('lock');
    lockPhone();
  };

  const handleOpenApp = (app: PhoneAppId) => {
    setActiveApp(app);
    setScreenState('app');
  };

  const handleHomeIndicator = () => {
    if (screenState === 'app') {
      setScreenState('home');
    } else if (screenState === 'home') {
      handleLock();
    }
  };

  const handleSelectWallpaper = (target: 'both' | 'lock' | 'home', spec: string) => {
    if (target === 'both' || target === 'lock') setLocalLockSpec(spec);
    if (target === 'both' || target === 'home') setLocalHomeSpec(spec);
    window.nismara?.setWallpaperSpec?.(target, spec);
  };

  const activeWallpaperStyle =
    screenState === 'lock'
      ? resolveWallpaperStyle(localLockSpec, 'ultramarine')
      : resolveWallpaperStyle(localHomeSpec, 'midnight');

  return (
    <div
      style={{
        width: 350,
        height: 758,
        position: 'relative',
        overflow: 'hidden',
        ...activeWallpaperStyle,
      }}
    >
      {/* Screen Render Switcher (Base layer) */}
      <div style={{ width: 350, height: 758, position: 'absolute', inset: 0, zIndex: 0 }}>
        {screenState === 'lock' && (
          <LockScreen telemetry={telemetry} onUnlock={handleUnlock} />
        )}

        {screenState === 'home' && (
          <HomeScreen
            telemetry={telemetry}
            onOpenApp={handleOpenApp}
            onLock={handleLock}
          />
        )}

        {screenState === 'app' && (
          <>
            {activeApp === 'dispatch' && (
              <DispatchApp telemetry={telemetry} onBack={() => setScreenState('home')} />
            )}
            {activeApp === 'nismara_id' && (
              <NismaraIdApp
                telemetry={telemetry}
                onBack={() => setScreenState('home')}
                onOpenSettings={() => handleOpenApp('settings')}
              />
            )}
            {activeApp === 'garage' && (
              <GarageApp
                telemetry={telemetry}
                onBack={() => setScreenState('home')}
                onSelectFleet={(fleetNumber) => window.nismara?.selectFleet?.(fleetNumber)}
              />
            )}
            {activeApp === 'telemetry' && (
              <TelemetryApp telemetry={telemetry} onBack={() => setScreenState('home')} />
            )}
            {activeApp === 'penalty' && (
              <PenaltyApp telemetry={telemetry} onBack={() => setScreenState('home')} />
            )}
            {activeApp === 'radio' && (
              <RadioApp
                telemetry={telemetry}
                onBack={() => setScreenState('home')}
                onRadioCommand={setRadioCommand}
                onCapturePtt={startRadioPttCapture}
                onCaptureController={startRadioControllerCapture}
                onCancelPtt={cancelRadioPttCapture}
                onResetPtt={resetRadioPtt}
              />
            )}
            {activeApp === 'storing' && (
              <StoringApp
                telemetry={telemetry}
                onBack={() => setScreenState('home')}
                onStoringCommand={sendStoringCommand}
              />
            )}
            {activeApp === 'settings' && (
              <SettingsApp telemetry={telemetry} onBack={() => setScreenState('home')} />
            )}
            {activeApp === 'wallpapers' && (
              <WallpapersApp
                telemetry={telemetry}
                lockSpec={localLockSpec}
                homeSpec={localHomeSpec}
                onSelectWallpaper={handleSelectWallpaper}
                frameColor={telemetry.phone_frame_color ?? 0}
                onBack={() => setScreenState('home')}
              />
            )}
          </>
        )}
      </div>

      {/* Status Bar (Floating top layer) */}
      <StatusBar />

      {/* Dynamic Island (Floating top layer) */}
      <DynamicIsland telemetry={telemetry} screenState={screenState} activeApp={activeApp} />

      {/* Home Indicator Bar (Floating bottom layer) */}
      <HomeIndicator onTap={handleHomeIndicator} />
    </div>
  );
};
