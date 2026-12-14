export interface CoachStop {
  progressive: number;
  isLastStop: boolean;
  inGameId?: string;
  name: string;
  type?: string;
  typeName?: string;
  passengersIn: number;
  passengersOut: number;
  drivenDistanceKm: number;
  departurePlanned?: number;
  departureActual?: number;
  arrivalPlanned?: number;
  arrivalActual?: number;
  delayMinutes?: number;
  onTime?: boolean;
  satisfactionAtStop?: number;
  realTimeEnd?: string;
}

export interface FleetVehicle {
  fleet_number: string;
  fleet_name: string;
  custom_name?: string;
  brand_name: string;
  model_name: string;
  model_type?: string;
  in_game_id?: string;
  game_id?: string;
  photo_url?: string;
  has_insurance?: boolean;
  wheels: string;
  odometer: number;
  status: string;
  maintenance_needed: boolean;
  maintenance_start_date?: string;
  maintenance_end_date?: string;
  jobs_count?: number;
  total_revenue?: number;
  total_fuel_used?: number;
  total_damage_cost?: number;
  unfix_engine?: number;
  unfix_transmission?: number;
  unfix_brakes?: number;
  unfix_tires?: number;
  maint_engine?: number;
  maint_tires?: number;
  maint_transmission?: number;
  maint_brakes?: number;
  last_maint_engine?: number;
  last_maint_tires?: number;
  last_maint_transmission?: number;
  last_maint_brakes?: number;
}

export interface GarageSummary {
  has_garage: boolean;
  status?: string;
  fuel_stock: number;
  fuel_capacity: number;
  fuel_level?: number;
  fuel_tank_level?: number;
  fleet_slot: number;
  fleet_slot_used: number;
  fleet_level?: number;
  fleet_slot_level?: number;
  safebox_stock: number;
  safebox_level?: number;
  max_penalty_tickets?: number;
  operational_cost?: number;
  fleet_operational_cost?: number;
  fuel_operational_cost?: number;
  safebox_operational_cost?: number;
  next_payment_date?: string;
}

export interface TelemetryData {
  speed: number;
  gear: number;
  gear_text?: string;
  rpm: number;
  max_rpm: number;
  fuel: number;
  fuel_capacity: number;
  fuel_range?: number;
  fuel_avg_consumption?: number;
  fuel_warning?: boolean;
  odometer: number;
  cruise_control: number;
  park_brake: boolean;
  motor_brake: boolean;
  retarder_level?: number;
  light_high_beam?: boolean;
  hazard_warning?: boolean;
  differential_lock?: boolean;
  electric_enabled: boolean;
  engine_enabled: boolean;
  speed_limit_kmh?: number;
  heading_deg?: number;
  pos_x?: number;
  pos_y?: number;
  pos_z?: number;
  trailer_connected?: boolean;

  water_temperature?: number;
  oil_temperature?: number;
  oil_pressure?: number;
  turbo_pressure?: number;
  battery_voltage?: number;
  brake_air_psi?: number;
  air_pressure?: number;

  job_active: boolean;
  is_resumed_job?: boolean;
  cargo: string;
  cargo_mass_kg: number;
  city_src: string;
  company_src: string;
  city_dst: string;
  company_dst: string;
  company_rep_available?: boolean;
  company_rep_score?: number;
  company_rep_tier?: number;
  company_rep_tier_label?: string;
  company_rep_bonus_pct?: number;
  company_rep_source_name?: string;
  company_rep_source_score?: number;
  company_rep_dest_name?: string;
  company_rep_dest_score?: number;
  distance_km: number;
  driven_distance_km?: number;
  planned_distance_km: number;
  nav_distance_km: number;
  job_market?: string;
  is_special_job?: boolean;
  active_job_db_id?: string;
  active_client_job_uuid?: string;
  is_offline_mode?: boolean;
  pending_offline_jobs_count?: number;
  active_job_locked_price?: number;
  active_job_sync_status?: string;
  checkpoint_status?: string;
  job_fuel_consumed_liters?: number;
  job_max_speed_kmh?: number;
  job_fines_count?: number;
  job_incidents_count?: number;
  job_accum_vehicle_damage?: number;
  job_accum_trailer_damage?: number;
  job_accum_cargo_damage?: number;
  contract_deadline_min?: number;
  reward_payout?: number;
  job_start_timestamp_sec?: number;
  hardcore_speeding_seconds?: number;
  hardcore_rest_overdue_minutes?: number;
  hardcore_auto_park_used?: boolean;
  hardcore_warp_detected?: boolean;
  hardcore_eligible_at_start?: boolean;
  hardcore_disqualified?: boolean;
  hardcore_disqualify_reason?: string;

  radio_running?: boolean;
  radio_connected?: boolean;
  radio_transmitting?: boolean;
  radio_volume?: number;
  radio_channel?: string;
  radio_speakers?: string;
  radio_input_device?: string;
  radio_output_device?: string;
  radio_input_devices?: string[];
  radio_output_devices?: string[];
  radio_ptt_label?: string;
  radio_ptt_controller_label?: string;
  radio_ptt_capture_active?: boolean;

  job_category?: 'truck' | 'car' | 'coach' | string;
  coach_stages_count?: number;
  coach_current_stage?: number;
  coach_total_passengers?: number;
  coach_satisfaction?: number;
  coach_min_satisfaction?: number;
  coach_stops?: CoachStop[];

  speed_grace_limit_sec?: number;
  invalid_grace_limit_sec?: number;
  overspeed_continuous_sec?: number;
  invalid_speed_continuous_sec?: number;
  max_continuous_overspeed_sec?: number;
  max_continuous_invalid_sec?: number;
  sustained_race_miles?: boolean;
  sustained_invalid_stats?: boolean;
  job_average_speed_kmh?: number;

  current_lateral_g?: number;
  current_longitudinal_g?: number;
  max_lateral_g?: number;
  max_braking_g?: number;
  harsh_braking_count?: number;
  sharp_turn_count?: number;
  hard_accel_count?: number;
  comfort_score?: number;

  has_last_job_receipt?: boolean;
  last_receipt_job_id?: string;
  last_receipt_game_mode?: string;
  last_receipt_distance_km?: number;
  last_receipt_revenue_nc?: number;
  last_receipt_base_nc?: number;
  last_receipt_mp_bonus_nc?: number;
  last_receipt_hardcore_nc?: number;
  last_receipt_nplus_nc?: number;
  last_receipt_cost_nc?: number;
  last_receipt_tax_nc?: number;
  last_receipt_xp?: number;
  last_receipt_penalty_pts?: number;
  last_receipt_is_hardcore?: boolean;
  last_receipt_hardcore_points?: number;
  last_receipt_stars_distance?: number;
  last_receipt_stars_mass?: number;
  last_receipt_stars_damage?: number;
  last_receipt_stars_fuel?: number;
  last_receipt_stars_fines?: number;
  last_receipt_stars_total?: number;
  last_receipt_disqualify_reason?: string;
  last_receipt_job_category?: string;
  last_receipt_passenger_satisfaction?: number;
  last_receipt_punctuality_rate?: number;
  last_receipt_comfort_score?: number;
  last_receipt_total_passengers?: number;

  wear_engine: number;
  wear_transmission: number;
  wear_cabin: number;
  wear_chassis: number;
  wear_wheels: number;
  wear_trailer?: number;
  cargo_damage: number;

  account_authenticated?: boolean;
  account_status_message?: string;
  last_sync_timestamp?: string;
  driver_name: string;
  driver_avatar?: string;
  driver_banner?: string;
  rank: string;
  rank_color?: string;
  role?: string;
  role_color?: string;
  total_nc: number;
  total_exp: number;
  level: number;
  joined_convoy?: number;
  penalty_points: number;
  point_price?: number;
  discount_booster?: number;
  discount_nismara_plus?: number;
  total_discount?: number;
  final_point_price?: number;
  safebox_tickets: number;
  max_penalty_tickets?: number;
  penalty_action_message?: string;
  penalty_action_is_error?: boolean;
  server_name: string;
  server_mode: string;
  nismara_plus_active?: boolean;
  nismara_plus_expired_at?: string;
  is_booster?: boolean;
  insurance_active?: boolean;
  insurance_rating?: number;
  insurance_expired_at?: string;
  nc_boost_active?: boolean;
  nc_boost_multiplier?: number;
  nc_boost_voucher_title?: string;
  top_manager_active?: boolean;
  top_manager_month?: string;
  discord_id?: string;
  steam_id?: string;

  auto_lock_on_close?: boolean;
  phone_frame_color?: number;
  lockscreen_wallpaper?: string;
  homescreen_wallpaper?: string;
  custom_wallpapers?: string[];
  wallpaper_downloading?: boolean;
  wallpaper_status_message?: string;
  toggle_hotkey_vk?: number;
  toggle_hotkey_mod?: number;
  toggle_hotkey_label?: string;
  toggle_controller_bind?: string;
  toggle_controller_label?: string;
  keyboard_capture_active?: boolean;
  controller_capture_active?: boolean;
  cabin_hud_enabled?: boolean;
  cabin_hud_edit_mode?: boolean;
  driver_token?: string;
  api_base_url?: string;
  plugin_version?: string;
  os_version?: string;
  build_version?: string;
  game_id?: string;
  game_name?: string;
  overlay_open_seq?: number;

  hc_traffic_ok?: boolean;
  hc_fatigue_ok?: boolean;
  hc_police_ok?: boolean;
  hc_parking_ok?: boolean;
  hc_road_events_ok?: boolean;
  hc_rain_prob_ok?: boolean;
  hc_advanced_coupling_ok?: boolean;
  hc_fuel_simulation_ok?: boolean;
  hc_air_brake_ok?: boolean;
  hc_forbidden_mods_found?: boolean;
  hc_forbidden_mods_list?: string;

  sdk_active?: boolean;
  is_paused?: boolean;

  fleet_number?: string;
  truck_name?: string;
  truck_brand?: string;
  truck_in_game_id?: string;
  has_matched_fleet?: boolean;
  active_fleet_index?: number;
  fleets?: FleetVehicle[];
  garage?: GarageSummary;

  storing_can_access?: boolean;
  storing_tier?: string;
  storing_open_count?: number;
  storing_has_active?: boolean;
  storing_state?: StoringIpcState;
}

export interface StoringProgressNote {
  authorName: string;
  currentCity?: string | null;
  message: string;
  autoGenerated?: boolean;
  at?: string | null;
}

export interface StoringOrder {
  id: string;
  spkNumber: string;
  gameId: string;
  serviceMode: 'storing_parts' | 'storing_towing' | string;
  status: string;
  dispatchFromCity: string;
  dispatchFromInGameId?: string;
  dispatchToCity: string;
  dispatchToInGameId?: string;
  estimatedDistanceKm: number;
  actualDistanceKm?: number | null;
  crewPayoutAmount: number;
  isSelfStoring?: boolean;
  ownerName: string;
  ownerDiscordId?: string;
  fleetNumber: string;
  fleetName: string;
  claimedByDiscordId?: string | null;
  claimedByName?: string | null;
  linkedJobId?: string | null;
  serviceDurationDays?: number;
  createdAt?: string | null;
  claimedAt?: string | null;
  progressNotes?: StoringProgressNote[];
}

export interface StoringMatchingJob {
  jobId: string;
  status: string;
  sourceCity: string;
  destinationCity: string;
  cargoName: string;
  distanceKm: number;
  statsType: string;
}

export interface StoringSaveSlot {
  id: string;
  label: string;
  profileName: string;
  path: string;
  modifiedMs: number;
  hasBackup: boolean;
  isSteamCloud: boolean;
}

export interface StoringActionResult {
  seq: number;
  action: string;
  ok: boolean;
  message: string;
  atMs: number;
}

export interface StoringIpcState {
  access?: {
    canAccess: boolean;
    tier: string;
    canModerate?: boolean;
    isOnCooldown?: boolean;
  };
  openOrders?: StoringOrder[];
  activeOrder?: StoringOrder | null;
  matchingJob?: StoringMatchingJob | null;
  stats?: {
    completedDeliveries: number;
    totalEarnings: number;
    avgRating: number | null;
  };
  saveSlots?: StoringSaveSlot[];
  gameId?: string;
  busy?: boolean;
  lastError?: string;
  lastActionResult?: StoringActionResult | null;
  updatedAt?: number;
}

export type PhoneScreenState = 'lock' | 'home' | 'app';

export type PhoneAppId =
  | 'telemetry'
  | 'dispatch'
  | 'nismara_id'
  | 'garage'
  | 'penalty'
  | 'radio'
  | 'storing'
  | 'wallpapers'
  | 'settings';
