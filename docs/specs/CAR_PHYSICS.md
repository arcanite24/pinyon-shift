# Spec: car physics for the M3 drive

| | |
| --- | --- |
| Spec ID | `SPEC-CAR-PHYSICS` |
| Status | complete for M3 and Slice 1: parameters resolve for all 240 cars; tyre (longitudinal, lateral, dirt, `VelDepFriction`), suspension, inertia, the gearbox states, reverse entry and pedal swap, the launch controller, Manual with clutch, brakes (torque, bias, pedal curve, no fade), aerodynamics and drafting, turbo and supercharger boost, the torque chain, the differentials, ABS, TCS, STM, auto-brake, the steering modes and the 3D driving line confirmed; the oracle lap (38.78 s) and Scenario B (8.57 m/s²) measured; remaining details under Unknowns |
| Written | 2026-11-22, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | [objects findings](../../site/findings/objects.toml), group "Car dynamics"; [content findings](../../site/findings/content.toml), group "Game database" |
| Implements it | `shift-engine`, physics module (not yet) |

## What it is

This spec covers what `shift-engine` `docs/M3_DRIVE_NEEDS.md` lists as
items 4 to 7 for one car driven by the engine's own physics:

- **4. Car parameters:** which database tables and columns give a stock
  car's mass, inertia, suspension, engine, drivetrain, brakes, aero and
  steering, in which units.
- **5. Tyre model:** the force a tyre makes from its slip and load, the
  curves it reads, and how often it runs.
- **6. Assists and input shaping:** the default assists and how the pad
  reaches throttle, brake and steering.
- **7. Oracle comparison:** the trace format of
  `tools/physics-behaviour.py`, two scenarios with the oracle's numbers,
  and a drive on analytic ground that needs no world collision.

The aim is the plan's M3 gate: 0-100 km/h and a lap within 2 % of the
oracle, and a car that feels right in a play test. It is not bit-exact
physics. Where the exact form would take long to recover, the spec gives a
measured fit that is good enough for the gate, and says so.

All values come from the player's own files at run time: the game
database (`media/db/gamedb.slt`, merged with v4 and the packages as
[FORMAT-CARS](../formats/CARS.md) does), `media/physics.zip` and the
car's archive. This spec names tables, columns and keys; it quotes only
counts and scalars measured on the oracle.

Evidence comes from three places:

- the database, read-only, over the merged rows (250 `Data_Car` rows, 240
  distinct car models);
- oracle traces of a stock Nissan Skyline GT-R V-Spec II (2002, car 445,
  the "R34", seed `acc9-stock`), from `pinyon_shift_physics_oracle`
  (RI-0.5) and `pinyon_shift_physics_trace`;
- reading the translated step's data flow (what each stage reads and
  writes), recorded in the findings.

### Frames and units

- **World:** metres, y up. The car's body frame has x across the car, y
  up and z along it (the model frame of FORMAT-CARS: +z to the rear).
- **The game's body units:** the step keeps mass in units of 100 kg and
  force in units of 100 N (so a 1,560 kg car has mass 15.6), lengths in
  metres, time in seconds and angles in radians. Database `BodyAero*`
  and `List_AeroPhysics` force columns (`Drag*`, `Downforce*`) are in
  **kgf at 150 mph (67.056 m/s)** and are converted to SI N/(m/s)² by
  `g / 67.056² = 9.80665 / 4496.507136 = 0.00218094839` (and `* 0.01`
  into `100 N` internal force units). Database columns are converted into
  these units when the car is built. An engine may work in SI
  throughout; the conversions below give SI.
- **Engine speed:** rad/s inside the step; rpm in the database and the
  trace (rpm = rad/s × 60 / 2π).

## Car parameters (item 4)

### How a stock car's rows are found

Every car row has exactly one row with `IsStock = 1` in each upgrade
table it uses. Select stock parts by `IsStock`, not by `Level`: stock
brakes, springs and anti-roll bars are level 1, other stock parts level 0.

| Key | Leads to |
| --- | --- |
| `Data_Car.Id` (the car) | `Ordinal` in `List_UpgradeCarBody`, `List_UpgradeEngine`, `List_UpgradeDrivetrain`, `List_UpgradeBrakes`, `List_UpgradeSpringDamper`, `List_UpgradeAntiSwayFront`, `List_UpgradeAntiSwayRear`, `List_UpgradeTireCompound`, `List_UpgradeRearWing`, `List_UpgradeRimSizeFront`, `List_UpgradeRimSizeRear` |
| `List_UpgradeCarBody.CarBodyID` (car × 1000) | `Data_CarBody.Id`; `CarBodyId` in `List_UpgradeCarBodyWeight`, `List_UpgradeCarBodyChassisStiffness`, `List_UpgradeCarBodyTireWidthFront`, `List_UpgradeCarBodyTireWidthRear`, `List_UpgradeCarBodyFrontBumper` (and hood, rear bumper, side skirt) |
| `List_UpgradeEngine.EngineID` | `Data_Engine`; `EngineID` in `List_UpgradeEngineCamshaft`, `List_UpgradeEngineFlywheel`, the turbo and supercharger tables and the other `List_UpgradeEngine*` tables |
| `List_UpgradeEngineCamshaft.TorqueCurveFullThrottleID` | `List_TorqueCurve.TorqueCurveID` |
| `List_UpgradeDrivetrain.DrivetrainID` | `Data_Drivetrain`; `DrivetrainID` in `List_UpgradeDrivetrainTransmission`, `…Differential`, `…Clutch`, `…Driveline` |
| `List_UpgradeSpringDamper.FrontSpringDamperPhysicsID`, `RearSpringDamperPhysicsID` | `List_SpringDamperPhysics` |
| `List_UpgradeAntiSway*.AntiSwayPhysicsID` | `List_AntiSwayPhysics` |
| `List_UpgradeTireCompound.TireCompoundID` | `List_TireCompound`, then its `FrictionMultiCurveLateralID` and `…LongitudinalID` into `List_TireFrictionMultiCurve`, then `TireFrictionCurveID0` and `…ID1` into `List_TireFrictionCurve` |
| `List_UpgradeRearWing.AeroPhysicsID`, `List_UpgradeCarBodyFrontBumper.AeroPhysicsID` | `List_AeroPhysics` |

**Count: all 240 distinct car models (and all 250 rows) resolve every
link above**, with exactly one stock row per table and every curve ID
present. 39 cars have a stock single turbo, 31 a twin turbo, 18 a
supercharger of one kind (`List_UpgradeEngineDSC`) and 1 of the other
(`List_UpgradeEngineCSC`); the rest are naturally aspirated. Drive types:
152 rear-wheel drive, 57 all-wheel drive, 31 front-wheel drive. Every
stock suspension is type 0 (independent). No car uses a CVT
(`CVTShiftTime` is −1 on every stock transmission). `Data_Motor` is
empty.

Upgrades change these values through the same tables (the non-stock
rows, `MassDiff`, `WeightDistDiff`, `DragScale` and the like). M3 needs
the stock car only.

### Mass, centre of mass and inertia

| Quantity | Table and column | Unit and rule | Evidence |
| --- | --- | --- | --- |
| Mass | `List_UpgradeCarBodyWeight.Mass` | kg, without a driver. `Data_Car.CurbWeight` holds the same in 100 kg, but the game does not take the weight from it (finding "not the car's weight in game") | body mass 15.6 for 1,560 kg; doubling `Mass` doubled the 0-100 time (#1019) |
| Front weight share | `List_UpgradeCarBodyWeight.CMBackFront` (also `Data_Car.WeightDistribution`) | fraction on the front axle | the front pair carries 57.5 % of the traced static load, the column within 1 % |
| Left-right share | `List_UpgradeCarBodyWeight.CMLeftRight` | fraction | data |
| Centre of mass height | `List_UpgradeCarBodyWeight.CMHeight` | metres above the ground at ride height | confirmed on the R34: the traced centre of mass sits 0.47 m above the contact triangles at rest (column 0.481), the hubs 0.31 to 0.32 m, so the centre of mass is 0.15 m above the hubs. The pitch arm the tyre forces act through is shorter (see scenario B, load transfer) |
| Inertia | `List_UpgradeCarBodyWeight.BlockDimX`, `BlockDimY`, `BlockDimZ` | the car's mass as a solid box of width X, height Y and length Z, in metres: I_xx = m (Y² + Z²) / 12, I_yy = m (X² + Z²) / 12, I_zz = m (X² + Y²) / 12 about the body axes | confirmed: the traced world inertia tensor, rotated into the body frame, is diagonal and equals the three box values to the printed precision |

### Suspension

Each axle has one `List_SpringDamperPhysics` row. **Its rates are per unit
of the car's mass:** the rate the step uses is the column × the car's mass.
In SI, a spring rate in N/m is `DefSpringRate` × mass in kg.

| Quantity | Column | Unit and rule | Evidence |
| --- | --- | --- | --- |
| Spring rate | `DefSpringRate` (Min and Max are the tuning range) | × mass (kg) → N/m | confirmed: front and rear rates in the trace equal the column × 15.6 within 0.01 % |
| Bump damping | `DefDampenBumpRate` | × mass → N·s/m | confirmed, same check |
| Rebound damping | `DefDampenReboundRate` | × mass → N·s/m | confirmed |
| Damper force limits | `DampenBumpClamp`, `DampenReboundClamp` | × mass → N; the damper force is clamped to them | confirmed values; the clamp is from the data flow |
| Ride height | `DefRideHeight` (also `Data_Car.FrontStockRideHeight`, `RearStockRideHeight`) | metres | the wheel's traced rest point is within 2 mm of the column |
| Travel | `MaxCompressHeight`, `MaxStretchDeltaFromRideHeight` | metres | probable from the names |
| Bump stop | `BumpstopStiffness`, `BumpstopDamping` | probably per mass like the springs | guess |
| Geometry | `StaticCamber`, `StaticToe`, `Caster` (degrees), `CamberChangeRatioCompression`, `CamberChangeRatioExpansion`, `ChassisPivotX`, `TirePivotX`, `SteerRotAxisTireOffsetX` | | names only; not needed on flat ground |
| Anti-roll bar | `List_AntiSwayPhysics.DefSwaybarStiffness` (`SwaybarDamping` not checked) | × mass (kg) → N/m. The force is the rate × the difference of the two wheels' compression, added to the more compressed wheel's load and taken from the other's | confirmed: over the oracle lap's first corner the traced bar force over the travel difference is 143.9 front and 96.0 rear (100 N/m), against 9.2352 × 15.6 = 144.1 and 6.1568 × 15.6 = 96.05 |

**The Mini 1566's ride (Q55).** Nothing lifts or stiffens the
`EXHIBITION_FEST_003` Minis: the event has `UpgradeAI` 0, and the AI
upgrade touches only mass, torque and friction anyway. They use the
stock row (`List_UpgradeSpringDamper` level 0, `IsStock` 1, physics rows
1566000 front and 1566100 rear): ride height 0.1703 m both axles (min =
max, not adjustable), `MaxCompressHeight` 0.0852 m, spring 39.808 front
and 22.392 rear, bump 3.1408 / 1.7667, rebound 4.7112 / 2.6501, bump
stop 200 and damping 2.0, all per kg of the car's mass. At the traced
606 kg that is 24.1 and 13.6 kN/m per wheel against static loads of
1.75 and 1.23 kN; the bump stop is 121 kN/m. Because every rate scales
with the mass, a heavier or lighter car sags the same. The upgraded
rows are lower and stiffer (level 3: 0.1277 m, springs 94.9 and 86.2),
and the AI does not use them. The 606 kg is the stock car (the stock
body row's `Mass` is 624.5 kg, `CMBackFront` 0.5875, `CMHeight`
0.4691), not an upgrade. The traces have no suspension travel, so
whether the oracle Minis touch the bump stops at the 2,700 m dip is not
measured.

The spring force is the rate × the compression from the rest point, and
the damper force the bump or rebound rate (by the sign of the suspension
velocity) × that velocity, clamped. Both act along the suspension at each
wheel; the step sums them with the anti-roll force into the wheel's
normal load. At rest the four normal loads sum to the car's weight (152.8
for 15.6 × 9.8, in 100 N).

### Engine

| Quantity | Table and column | Unit and rule |
| --- | --- | --- |
| Full-throttle torque curve | `List_TorqueCurve` row `TorqueCurveFullThrottleID`: `TorqueScale` × `v0`…`v(NumTorqueValues−1)` | N·m. Sample i is at i × `TorqueCurveMaxRPM` / (`NumTorqueValues` − 1) rpm; interpolate linearly. The samples are normalised to 1.0 at their peak, and the last sample is a negative sentinel, not torque |
| Closed-throttle torque | `List_TorqueCurve.ZeroThrottleTorqueScale` | N·m of engine braking (`T_closed = c_closed * ZeroThrottleTorqueScale`, where for ICE engines `c_closed` ramps linearly from `0` at `800 rpm` to `-1.0` at peak-power RPM `w_peak_power`, stays flat at `-1.0` through `RedlineRPM`, and ramps to `-2.63` at `TorqueCurveMaxRPM`), confirmed |
| Rev limit | `List_UpgradeEngineCamshaft.RedlineRPM` | rpm. The traced limiter (the clamp of engine speed) sits about 1.0 × the redline column; the dashboard's shift light at 0.9 × |
| Idle and stall | `List_UpgradeEngineCamshaft.StallRPM` | rpm (`w_stall = StallRPM * pi / 30`). Reset initializes `omega_eng = w_stall + 0.1` rad/s; per-step idle clamp opens the clutch (`c = 1.0`, `e = 0.0`), updates driveline state, and clamps `omega_eng = w_stall` whenever `omega_eng <= w_stall` (preventing `T_closed < 0` at `throttle = 0` from stalling below `StallRPM`); traced idle sits 0 to 100 rpm below the column |
| Engine inertia | `Data_Engine.MomentInertia` + `List_UpgradeEngineFlywheel.MomentInertia` | kg·m² (plus `Motor.MomentInertia` on hybrid/electric drivetrains); the runtime solver uses this sum directly (`0.20350672` kg·m² on stock R34) with zero `0.71` multiplier on inertia or closed-throttle torque (see "Engine inertia and free rev") |
| Boost | stock `List_UpgradeEngineTurboSingle`/`Twin` (`MomentInertia`, `MinScale`, `MaxScale`, `PowerMinScale`, `PowerMaxScale`, `RobScale`, `TorqueDropOff*`) or `List_UpgradeEngineDSC`/`CSC` (`ZeroRPMScale`, `RedlineRPMScale`, `RobScale`, `TorqueDropOff*`) | multipliers on the curve (`RobScale` folds into `S_upg`; SC uses `range = RedlineRPM` and `15 Hz` boost lag at runtime); see the torque chain below |
| Wheel share | `Data_Car.GameTorqueScale` | multiplier applied only when forming wheel/axle drive torque `T_drive` (not to `T_engine` or open-clutch `d(omega_eng)/dt`) |

**Engine torque, forced induction and `GameTorqueScale` (confirmed).** Internally, the drivetrain solver stores torques in `100 N·m` (`0.01 * N·m`), inertia in `100 kg·m²` (`0.01 * kg·m²`), and power in `100 W` (`0.01 * W`, where `1 hp = 745.7 W` = `7.457` internal units); all equations below are written in SI (`N·m`, `kg·m²`, `W`, `rad/s`, `psi`):

1. **`S_upg` scaling, base curve lookup & negative closed-throttle torque:** let `S_upg` be the additive torque scale across installed engine upgrades (`Intake`, `FuelSystem`, `Ignition`, `Exhaust`, `Valves`, `Displacement`, `PistonsCompression`, `Manifold`, `OilCooling`, `RestrictorPlate` `TorqueScale` columns), **plus** `(Turbo.RobScale - 1.0)` when a turbo is active and `(SC.RobScale - 1.0)` when a supercharger is active:
   - `S_upg = 1 + Σ (TorqueScale_i − 1) + (Turbo.RobScale − 1) + (SC.RobScale − 1)`, where the turbo and supercharger terms are 0 when that part is absent (`0.9224` on stock R34; `1.0` on stock NA cars without upgrades; `> 1.0` on stock Showcase cars `1566`/`1567`/`1568` and upgraded engines).
   - **Positive WOT torque curve scaling:** at initialization, every positive sample of the WOT torque curve is multiplied by `S_upg` (`T_wot_base(omega_eng) = S_upg * T_wot_stock_curve(omega_eng)`; negative sentinel untouched).
   - **Unscaled terms:** **`T_closed` and hybrid/electric `T_extra` are NOT multiplied by `S_upg`** (`T_closed` scales only by `ZeroThrottleTorqueScale`, and `T_extra` scales only by `Motor.TorqueScale`).
   - At `omega_eng` (rad/s), evaluate `T_wot_base(omega_eng)`, additive extra torque `T_extra` (`0` on stock R34), and **negative** closed-throttle engine-braking torque `T_closed = c_closed * ZeroThrottleTorqueScale`:
     - Let `w_low = 83.77576 rad/s` (`800 rpm` for standard ICE engines; `0` for electric/hybrid motors), `w_peak_power` be the engine speed of peak boosted power (`argmax_omega (omega * T_wot_boosted(omega))`, about `6,800 rpm` on stock R34), `w_red = RedlineRPM * pi / 30` (`8,000 rpm` on R34), `w_max = TorqueCurveMaxRPM * pi / 30`, and `d_omega = w_max / (NumTorqueValues - 1)`.
     - Below `8 * d_omega` (`< 800 rpm` on a 100-rpm curve) an ICE engine uses a small positive 9-point idle-assist ramp (`0.10` at 0 down to `0.0` at `8 * d_omega`) rather than negative braking.
     - From `w_low` to `min(w_peak_power, w_red)`: `c_closed = -(omega_eng - w_low) / (w_peak_power - w_low)`, ramping linearly from `0.0` at `800 rpm` to `-1.0` at `w_peak_power`.
     - From `w_peak_power` to `w_red`: flat **`c_closed = -1.0`** (`T_closed = -132.816 N·m` on stock R34, matching the oracle lap's `-132.98 N·m` at 6,880–7,088 rpm and `-112.5 N·m` at 5,914 rpm).
     - Above `w_red` (`RedlineRPM` to `TorqueCurveMaxRPM`, over-rev): `c_closed = -1.0 - 1.63 * (omega_eng - w_red) / (w_max - w_red)` (reaching `-2.63` at `w_max`, or `-2.63` directly when `w_max <= w_red`).
2. **Turbo spool-up lag ODE (single/twin/quad turbo):**
   - **Derived constants:**
     - `PowerMin = 745.7 * PowerMinScale` W (`7,457 W` = `10 hp` on stock R34, `PowerMinScale = 10.0`)
     - `PowerMax = 745.7 * PowerMaxScale` W (`90,975 W` = `122 hp` on stock R34, `PowerMaxScale = 122.0`)
     - `tau_turb = 0.01 * MomentInertia` s (`0.19 s` on stock R34, `List_UpgradeEngineTurboTwin.MomentInertia = 19.0`)
     - `BoostMinPSI = 3.675` psi (constant `0.25 atm`, matching the BOV dump pressure — never derived from `MinScale`)
     - `BoostMaxPSI = 14.7 * (2.0 * (MaxScale - 1.0) + 1.0)` psi (`27.930 psi` on R34)
     - `MinScale_eff = 1.0 + (MinScale - 1.0) / S_upg` (strictly the lower output bound of `f_boost`; `0.869905` on stock R34)
     - `MaxScale_eff = 1.0 + ((MaxScale - 1.0) + (IC_MaxScaleScale - 1.0)) / S_upg` (`1.487858` on stock R34; intercooler `IC_MaxScaleScale = 1.0` stock)
     - `TorqueDropOffW0 = (pi / 30) * TorqueDropOffRPM0`, `TorqueDropOffW1 = (pi / 30) * TorqueDropOffRPM1` (`9,000` and `15,000` rpm on R34)
   - **Blow-Off Valve (BOV) hysteresis:** closes (`bov_open = false`) when `throttle > 0.05`; opens (`bov_open = true`) when `throttle < 0.01` and boost hold/suppression flags are zero.
   - **Turbine power target & lag ODE:** using previous-step engine power `P_engine = omega_eng * T_engine_prev` (W):

```text
P_target   = 0                                   (blow-off valve open)
           = clamp(P_engine, 7,457 W, 745,700 W)  (valve closed; 10 to 1,000 hp)
dP_turb/dt = (P_target − P_turb) / tau_turb
P_turb     = clamp(P_turb + dP_turb/dt × dt, 0, PowerMax)
```

On the stock R34 `tau_turb` is 0.19 s and `PowerMax` 90,975 W.

   - **Boost pressure & 15 Hz filter:** if `bov_open`, `b_target_psi = 3.675` psi; else `u_p = clamp((P_turb_W - PowerMin) / (PowerMax - PowerMin), 0.0, 1.0)` and `b_target_psi = lerp(BoostMinPSI, BoostMaxPSI, u_p)`. Filter `b_psi += (b_target_psi - b_psi) * 15.0 * dt`.
   - **Boost multiplier `f_boost` & `TorqueDropOff`:** compute `u_b = clamp((b_psi - BoostMinPSI) / (BoostMaxPSI - BoostMinPSI), 0.0, 1.0)` (with order-safe min/max bounds around `BoostMinPSI = 3.675` and `BoostMaxPSI`) and `f_boost = lerp(MinScale_eff, MaxScale_eff, u_b)`. When `f_boost > 1.0`, attenuate **only the excess** `excess = f_boost - 1.0` over `omega_eng`:

```text
s0     = TorqueDropOffScale0 * excess + 1.0
s1     = TorqueDropOffScale1 * excess + 1.0
u_drop = clamp((omega_eng - min(TorqueDropOffW0, TorqueDropOffW1))
               / |TorqueDropOffW1 - TorqueDropOffW0|, 0.0, 1.0)
f_boost = lerp(s0, s1, u_drop)
```

   - **Static `SimPeakTorque` / `SimPeakPower` evaluation:** during car setup peak-torque and peak-power sweeps (populating `T_wot_peak`, `w_peak_power`, `Data_Car.SimPeakTorque * 100`, and `Data_Car.SimPeakPower * 100`), the solver sweeps WOT torque-curve sample bins sequentially `i = 0 .. count - 1` up to `RedlineRPM` (`count = min(round(w_red / d_omega) + 1, NumTorqueValues, 186)` at `omega_i = i * d_omega`, `d_omega = w_max / (NumTorqueValues - 1)`), starting with previous-bin boosted power `P_prev = 0.0` W before bin `0`. At each bin `i`, a turbocharger evaluates `u_p = clamp((P_prev - min(PowerMin, PowerMax)) / |PowerMax - PowerMin|, 0.0, 1.0)` and `f_boost = lerp(MinScale_eff, MaxScale_eff, u_p)` (applying excess-only `TorqueDropOff` at `omega_i` if `f_boost > 1.0`), combines `f_total` with any supercharger/rob factor to form `T_wot_boosted[i] = f_total * T_wot_base[i]`, and updates `P_prev = omega_i * T_wot_boosted[i]` for bin `i + 1`. This bin-to-bin power carry-forward (`P_prev` below `PowerMax` entering the `1,100 rpm` peak bin on `BUS_TOUR_12` -> `2574.8924` vs `2574.8915 N·m`, and delaying full spool on the other 7 power/lag-limited turbo cars) reproduces `176/176` `Data_Car.SimPeakTorque * 100` (`<= 0.0013 N·m`) and `176/176` `Data_Car.SimPeakPower * 100` (`<= 0.75 W`) rows in `gamedb.slt`.

   - **No timed overboost in FH1, `RobScale` instead:** the game also has a timed overboost (`RobMinRPM`, `RobMaxRPM`, `RobRampTime`, `RobMaxDuration`), but in Horizon 1 its parameters are always zero at car load and nothing in `gamedb.slt` or `PhysicsSettings.ini` sets them, so it never engages and its factor `f_rob` is always 1. Instead, the DB `List_UpgradeEngine*.RobScale` column is wired directly into `S_upg` above (unconditionally scaling `T_wot_base` while dividing `(MinScale - 1)`, `(MaxScale - 1)`, `(ZeroRPMScale - 1)`, and `(RedlineRPMScale - 1)` by `S_upg`).
3. **Superchargers (`List_UpgradeEngineDSC`, `List_UpgradeEngineCSC`) & combined WOT multiplier:** both `DSC` and `CSC` share `range = RedlineRPM` (`w_red = RedlineRPM * pi / 30`), include `RobScale` in `S_upg` (`f_rob = 1.0`), and use excess-only `TorqueDropOff` (`1.0` when absent):
   - **Derived constants:**
     - `ZeroRPMScale_eff = 1.0 + (ZeroRPMScale - 1.0) / S_upg`
     - `RedlineRPMScale_eff = 1.0 + ((RedlineRPMScale - 1.0) + (IC_MaxScaleScale - 1.0)) / S_upg`
     - `BoostMinPSI_sc = 3.675` psi (`0.25 atm`)
     - `BoostZeroPSI = 14.7 * (2.0 * (ZeroRPMScale - 1.0) + 1.0)` psi
     - `BoostRedlinePSI = 14.7 * (2.0 * (RedlineRPMScale - 1.0) + 1.0)` psi
   - **Runtime `15 Hz` boost lag:** at each step, compute `u_rpm = clamp(omega_eng / w_red, 0.0, 1.0)`, `b_wot_psi = lerp(BoostZeroPSI, BoostRedlinePSI, u_rpm)`, `b_target_sc = lerp(3.675, b_wot_psi, throttle)`, filter `b_psi_sc += (b_target_sc - b_psi_sc) * 15.0 * dt`, and evaluate `f_sc = lerp(min(1.0, ZeroRPMScale_eff), RedlineRPMScale_eff, clamp((b_psi_sc - 3.675) / (BoostRedlinePSI - 3.675), 0.0, 1.0))` (with order-safe min/max PSI bounds). Note that this asymmetric `BoostMinPSI_sc = 3.675` psi runtime normalization and `min(1.0, ZeroRPMScale_eff)` lower bound vs the static RPM-lerp below is authentic to the binary: `DSC` cars (`ZeroRPMScale == RedlineRPMScale > 1.0`, `BoostZeroPSI == BoostRedlinePSI`, `min(1.0, ZeroRPMScale_eff) == 1.0`) are unaffected at WOT, whereas on `CSC` (`KOE_CCXR_09`, `ZeroRPMScale = 0.76`, `BoostZeroPSI = 7.644 psi`, `BoostRedlinePSI = 38.220 psi`) runtime steady-state `f_sc` at `50% RedlineRPM` is `1.3120` vs `1.2571` static (`+4.4%`).
   - **Static `SimPeakTorque` evaluation:** during setup peak-torque sweeps, superchargers evaluate directly at full throttle without lag: `f_sc = lerp(ZeroRPMScale_eff, RedlineRPMScale_eff, clamp(omega_eng / w_red, 0.0, 1.0))`.
   - **Excess-only `TorqueDropOff`:** when `f_sc > 1.0`, attenuate **only the excess** `excess_sc = f_sc - 1.0` over `omega_eng` using the exact same formula as `f_boost`: `1.0 + (f_sc - 1.0) * lerp(TorqueDropOffScale0, TorqueDropOffScale1, u_drop)` (clamped over `[TorqueDropOffW0, TorqueDropOffW1]`).
   - **Combined WOT torque** (`T_wot_base` already includes `S_upg`):

```text
f_total       = 1.0 + (f_sc - 1.0) + (f_boost - 1.0) + (f_rob - 1.0)
T_wot_boosted = T_wot_base × f_total × k_limiter × mod_scales
```

   where `k_limiter` is 0.05 while the rev limiter cuts and 1 otherwise, `mod_scales` default to 1 and `f_rob` is 1. On stock R34 (`S_upg = 0.9224`, `T_wot_base = 289.7122 * 0.9224 = 267.2305 N·m`, `MaxScale_eff = 1.0 + 0.45 / 0.9224 = 1.487858`), `T_wot_boosted = 267.2305 * 1.487858 = 289.7122 * (1.0 + (1.45 - 1.0) + (0.9224 - 1.0)) = 397.6010 N·m`, matching `Data_Car.SimPeakTorque * 100 = 397.601 N·m` to 6 digits (and matching `176/176` `Data_Car.SimPeakTorque * 100` rows within `<= 0.0013 N·m` and `176/176` `SimPeakPower * 100` rows within `<= 0.75 W` in `gamedb.slt` via the sequential `P_prev` static sweep above).
4. **Throttle blend (`T_engine`) & `StallRPM` idle-speed clamp:**

```text
T_engine = clamp(throttle, 0.0, 1.0) * (T_wot_boosted + T_extra - T_closed) + T_closed
```

   Because `T_closed <= 0` at `omega_eng >= 800 rpm` (`T_closed` is not scaled by `S_upg`), `throttle = 0` yields negative engine braking (`T_engine = T_closed = -132.816 N·m` across the `6,800..8,000 rpm` plateau on stock R34). To prevent `T_closed < 0` from driving the engine below idle when `throttle = 0`, the solver enforces a per-step **`StallRPM` idle clamp** (`w_stall = StallRPM * pi / 30`): whenever `omega_eng <= w_stall`, it opens the clutch (`c = 1.0`, `e = 0.0`, unlocking the driveline), transitions the gearbox state (`0`, or `7` stall recovery when `throttle > 0`; `10` in drivetrain mode `5`), and hard-clamps `omega_eng = w_stall` (on reset, `omega_eng` initializes to `w_stall + 0.1` rad/s).
5. **`GameTorqueScale` split, direct `J`, and the `0.71` trace-normalization artifact:** `Data_Car.GameTorqueScale` (`0.775` on R34, clamped to `[0.5, 1.5]`) is **not** applied to `T_engine` or to open-clutch engine acceleration. Instead, `GameTorqueScale` applies **only** when forming wheel/axle drive torque `T_drive`:
   - **Clutch locked:** `T_drive = GameTorqueScale * gear_ratio * final_drive * T_engine`; `d(omega_eng)/dt` is derived kinematically from coupled wheel angular accelerations multiplied by `gear_ratio * final_drive`.
   - **Clutch open:** `T_clutch` is evaluated against unscaled `T_engine`; wheel/axle drive torque is `T_drive = GameTorqueScale * gear_ratio * final_drive * T_clutch`; and engine angular acceleration is `d(omega_eng)/dt = (T_engine - T_clutch) / J`, where `J = Data_Engine.MomentInertia + List_UpgradeEngineFlywheel.MomentInertia` (`0.0957 + 0.10780672 = 0.20350672` kg·m² on stock R34; plus `Motor.MomentInertia` on hybrid/electric drivetrains), with **zero `0.71` multiplier on `J` or `T_closed`**.
   - **Origin of the `~0.71` trace regression artifact:** During car setup, the solver scans the boosted WOT torque curve to record peak boosted engine torque `T_wot_peak` (`397.6010` N·m on R34, matching `Data_Car.SimPeakTorque * 100`) and peak closed-throttle magnitude (`|T_closed_peak| = 2.63 * ZeroThrottleTorqueScale = 349.306` N·m at `TorqueCurveMaxRPM`), and normalizes the oracle trace's engine-load field (`+396`) as `clamp(T_engine / T_wot_peak, -1.0, 1.0)` when `T_engine >= 0` and **`clamp(T_engine / |T_closed_peak|, -1.0, 1.0)`** when `T_engine < 0` (yielding `-132.816 / 349.306 = -0.3802` across the `6,800..8,000 rpm` plateau on stock R34, matching the apparent `93.8` N·m closed-throttle fit: `~0.71 × ZeroThrottleTorqueScale = (~0.71 × |T_closed_peak|) × (-load) = 246.7 N·m × 0.3802` across the `6,800..8,000 rpm` plateau). Regressing open-clutch `d(omega_eng)/dt` against unboosted `TorqueScale * load` (`289.7122 * load`) instead of `T_wot_peak * load` (`397.6010 * load`) divides out `289.71 / 397.60 = 0.729` (averaging `~0.71` across spool-up) into `J`, producing the apparent `0.145` inertia artifact; meanwhile, on the closed-throttle plateau (`T_engine = -132.816` N·m), `132.816 / 0.20350672 = 652.64 rad/s²` matches the empirical `93.8 / 0.145 = 646.90 rad/s²` (`0.88%`) directly with zero `0.71` factor.

**Engine inertia and free rev (measured fit & ODE verification).** With the clutch fully open (standing start, gear change, rev-match) on the R34, the earlier empirical fit regressed engine angular acceleration against unscaled `TorqueScale` × `load` (`+396`), yielding an apparent effective `J_fit = 0.145` (`= 0.71 × 0.20350672`) on positive load (median 0.1445 to 0.1461 in four runs, flat from 1,600 to 4,900 rpm) and an apparent `93.8` N·m (`~0.71 × ZeroThrottleTorqueScale`, i.e., `246.7 N·m × (-load)` where `load = -0.3802` across the `6,800..8,000 rpm` plateau) on closed-throttle steps. As established above, that `~0.71` ratio is solely the normalization factor `TorqueScale / T_wot_peak` (`289.71 / 397.60 ≈ 0.729` at peak, `~0.71` during spool) on `+396`: the actual runtime solver uses `J = Data_Engine.MomentInertia + List_UpgradeEngineFlywheel.MomentInertia = 0.20350672` kg·m² and unscaled `T_engine` (`d(omega_eng)/dt = (T_engine - T_clutch) / J`, with `GameTorqueScale` applied only to wheel `T_drive`), giving closed-throttle deceleration `132.816 / 0.20350672 = 652.64 rad/s²` (within `0.88%` of `93.8 / 0.145 = 646.90 rad/s²`). With `StallRPM` idle clamping holding `omega_eng >= 800 rpm` while `T_engine <= 0`, note that `AccelDelaySpeed = 5.0 /s` is a `0.20 s` full-travel ramp (`0 -> 1`, which starting from `throttle(0) = 0.0` at `t = 0` yields `2,311.4 rpm` at `0.3 s` and `4,736.1 rpm` at `0.5 s` under the `c_closed` curve above). In Scenario A, `t = 0` is defined at the first sampled step with `gas > 0.05` (`0.01 s` after trigger onset at `AccelDelaySpeed = 5.0 /s`): starting from `throttle(0) = 0.05` and ramping at `5.0 /s` to `1.0` at `t = 0.19 s`, 359 Hz ODE integration matches both the open-clutch free-rev (`2,402.9 rpm` at `0.3 s` vs oracle `2,395`, `+0.33%`; `4,886.2 rpm` at `0.5 s` vs oracle `4,857`, `+0.60%`, `load = 0.824..0.828` vs oracle `0.83`; `throttle(0) = 0.04` gives `2,384.9 / 4,856.9 rpm`) and locked 1st-gear acceleration (`42.4..42.8 km/h` at `2.0 s`, `53.7..54.4` at `2.5 s`, `64.1..64.9` at `3.0 s` vs oracle `42.6 / 54.0 / 64.4 km/h` using `c_drag = 185.141 * 9.80665 / 67.056² = 0.403783 N/(m/s)²`) simultaneously. The engine alone (`0.0957`) is far below `0.20350672`, confirming the flywheel (`0.10780672`) counts with the clutch open. In gear, `GameTorqueScale` scales wheel `T_drive` directly, and on the R34 the net full-throttle drive-side torque chain matches the trace (`k = 1.00 ± 0.02` over 1st and 2nd gear between 4,900 and 7,600 rpm in two runs).

**All-wheel drive and limited-slip differentials (confirmed).** The clutch output speed is the axle speeds weighted by the split: (1 − `RearToqueSplit`) × front + `RearToqueSplit` × rear, each axle the mean of its wheels × gear × final drive (0.3 front, 0.7 rear on the R34, matching to about 1 rpm in the clutch-open steps of a stop). Let `T_drive = GameTorqueScale * T_clutch * gear_ratio * final_drive` (signed, with **no `fabs`** and **no gear-sign inversion**; `T_clutch = T_engine` when locked). All `LimitedSlipRelVelClamp` columns are stored in **rpm** and converted to **rad/s** at car init via `dw_clamp = LimitedSlipRelVelClamp * pi / 30` (`50.0 rpm -> 5.236 rad/s` on stock R34). Every differential (`Front`, `Rear`, and `Center` in AWD; single active axle in 2WD) evaluates the exact same locking law against that **same unsplit signed `T_drive`**:

```text
T_lock_max = T_accel                                                if T_def_in == 0
           = lerp(T_decel, T_accel,
                  clamp((T_drive - min(0, T_def_in))
                        / (max(0, T_def_in) - min(0, T_def_in)), 0, 1))   otherwise
dw         = omega_left - omega_right                               (axle, rad/s)
           = 0.5 * (omega_FL + omega_FR) * (R_front / R_rear)
             - 0.5 * (omega_RL + omega_RR)                          (AWD center, rad/s)
T_lock     = clamp(dw / (LimitedSlipRelVelClamp * pi / 30), -1.0, 1.0) * T_lock_max
```

where `T_accel` is `LimitedSlipTorqueAccel`, `T_decel` is `LimitedSlipTorqueDecel`, and `T_def_in` is `LimitedSlipAccelDefInputTorque` (none of the LSD torque columns are multiplied by `FinalDriveRatio` — `CenterLimitedSlipTorqueAccel` acts directly at the axles). Across all `493/493` `List_UpgradeDrivetrainDifferential` rows in `gamedb.slt`, `T_def_in = 50.0 N·m` (`0` negative rows), so the envelope reduces to `clamp(T_drive / 50.0, 0, 1)`. Crucially, because `T_drive` is **signed**, both forward-gear engine braking (`T_clutch < 0`) and Reverse driving (`GearRatio0 < 0`, `T_clutch > 0`, giving `T_drive < 0`) yield `T_drive <= 0`, which evaluates `clamp(T_drive / T_def_in, 0, 1) = 0` and selects `T_lock_max = T_decel`.

- **FWD / RWD:** the driven axle receives `T_left = 0.5 * T_drive - T_lock`, `T_right = 0.5 * T_drive + T_lock` (opposing the faster wheel, i.e., `±T_lock` per wheel), solved analytically against coupled 2-wheel + engine/flywheel inertia.
- **AWD:** with `s_r = RearToqueSplit`, open drive torque per wheel is `0.5 * (1 - s_r) * T_drive` on each front wheel and `0.5 * s_r * T_drive` on each rear wheel (scaled by `R_rear / (s_r * R_front + (1 - s_r) * R_rear)` front and `R_front / (s_r * R_front + (1 - s_r) * R_rear)` rear when front/rear rolling radii differ). Center LSD adds **`-T_lock_center` to each front wheel** and **`+T_lock_center` to each rear wheel** (`2 * T_lock_center` total axle-to-axle transfer), Front LSD adds `-T_lock_front` to FL and `+T_lock_front` to FR, and Rear LSD adds `-T_lock_rear` to RL and `+T_lock_rear` to RR, solved simultaneously via the coupled 4×4 driveline inertia matrix inverse. On the stock R34, all three `…LimitedSlipTorqueDecel` columns (centre, front and rear) are `0.0 N·m`, so no LSD locking engages whenever `T_drive <= 0` — neither under forward engine braking nor during reverse launch while `T_clutch > 0` (`CenterLimitedSlipTorqueAccel = 255 N·m` engages only when `T_drive > 0`).

### Drivetrain

| Quantity | Table and column | Unit and rule |
| --- | --- | --- |
| Layout | `Data_Drivetrain.DrivetypeID` (also `Data_Car.DriveTypeID`) | 1 FWD, 2 RWD, 3 AWD (`List_DriveType`) |
| Gear ratios | `List_UpgradeDrivetrainTransmission.GearRatio0`…`GearRatio8`, `NumGears` | `GearRatio0` is reverse (negative); `NumGears` counts reverse, so a 6-speed has 7; unused gears hold −1 |
| Final drive | `…Transmission.FinalDriveRatio` | |
| Shift time | `…Transmission.GearShiftTime` | seconds |
| Gearbox and driveline inertia | `…Transmission.MomentInertia`, `List_UpgradeDrivetrainDriveline.MomentInertia` | kg·m² |
| Clutch | `List_UpgradeDrivetrainClutch.ClutchMaxTorque` (N·m), `ClutchInTime`, `ClutchOutTime` (s) | |
| Differentials | `List_UpgradeDrivetrainDifferential`: `Front`/`Rear`/`CenterLimitedSlipTorqueAccel` and `…Decel` (N·m of locking torque), `…RelVelClamp`, `…AccelDefInputTorque`, `RearToqueSplit` (sic; AWD share to the rear) | confirmed: locking torque law above; AWD split confirmed (the R34's rear tyres made 67 % of the traced drive force, within 3 points of the column) |
| Wheel inertia | `List_TireCompound.MomentInertia` | kg·m² per wheel (one value on every compound) |

### Clutch and gearbox states

In the oracle trace convention, the clutch value `c` runs from `1` (open) to `0` (locked); equivalently, engagement fraction `e = 1 - c` runs from `0` (open) to `1` (locked). When implementing the solver's direct inertia `J = Data_Engine.MomentInertia + List_UpgradeEngineFlywheel.MomentInertia` (`0.20350672` kg·m² on stock R34) with unscaled `T_engine` and `T_clutch` (`d(omega_eng)/dt = (T_engine - T_clutch) / J`) and `GameTorqueScale` applied only to wheel/axle `T_drive = GameTorqueScale * gear_ratio * final_drive * T_clutch`, do not apply any `0.71` multiplier to `J` or `T_closed`. (The earlier `(1 - c) * ClutchMaxTorque * 0.72` figure was a joint measured fit over 63 launch steps, rms 10 N·m, paired with the apparent `J = 0.145` unscaled-`TorqueScale` regression.) The gearbox is a 9-state machine (`0..9`, skipping unused ID or using `8` parked and `9` neutral):

| State | Name | What it does | Clutch engagement `e = 1 - c` |
| --- | --- | --- | --- |
| `0` | Engaged / moving | standing start, or reverse just selected | `e` falls/releases on reverse entry (`c = 1`) |
| `1` | Launch | slips the clutch to hold the engine at a falling target (below) | servo |
| `2` | Locked / driving | normal driving | `e = 1.0` (`c = 0`), ramps to locked at `1 / ClutchOutTime` |
| `3` | Clutch in | a shift was requested; unlocks the driveline immediately (`driveline_unlocked = 1`) and zeroes throttle (`throttle = 0`) | ramps `e: 1 -> 0` (`c: 0 -> 1`) over `ClutchInTime`; enters state `4` once `c >= 1` |
| `4` | Gear change | dwell `GearShiftTime * shift_scale`, then sets state `5` and changes gear number | `e = 0` (`c = 1`) |
| `5` | Rev-match | holds until `dt_in > 0.05` s and engine RPM matches `wheel_omega * gear_ratio * final_drive`, then enters state `6` | `e = 0` (`c = 1`) |
| `6` | Clutch out | power returns as clutch engages | ramps `e: 0 -> 1` at `1 / ClutchOutTime` |
| `7` | Stall / idle recovery | recovers if throttle applied and `rpm > gear_rpm` | `e = 1` (`c = 0`) |
| `8` | Parked / frozen | car inactive / frozen | frozen |
| `9` | Neutral | neutral gear | decoupled |

Driveline lock transition locks the driveline when `(omega_eng - target_eng_rpm)` crosses zero (or `e >= 0.99`) and wheel/clutch torque match. In the rev-match and clutch-out states the throttle the engine sees is the blend of the driver's throttle and the gearbox's own request by the clutch state, so power returns as the clutch closes.

**Launch (confirmed).** In gearbox state `1`, let `omega_avg = (1 / N_driven) * sum_i(omega_i)` and `slip_avg = (1 / N_driven) * sum_i(|norm_slip_ratio_i|)` be the unweighted driven-wheel means (`N_driven = 4` AWD, `2` for 2WD). From open, the box enters launch when the throttle is above `0.1`, the brake below `0.1`, the clutch output speed at most `700` rpm and the engine speed above `lerp(S0, StartRPM, throttle)`, where `S0 = idle + 0.2 * (StartRPM - idle)` and `idle` is `StallRPM`. Rolling faster than `700` rpm at the clutch it goes to rev-match instead. In launch, with launch timer `t_launch` in `[0, 1.5]` s (`tau = clamp(t_launch / 1.5, 0, 1)`), the oracle trace on the R34 (`StartRPM = 4,856`, `RedlineRPM = 8,000`, `idle = 800`) follows a falling envelope over `tau`:

```text
rpm_low    = lerp(idle + 0.20 * (StartRPM - idle), idle + 0.01 * (StartRPM - idle), tau)
rpm_top    = lerp(StartRPM + 0.20 * (redline - StartRPM), idle + 0.30 * (StartRPM - idle), tau)
target_rpm = lerp(rpm_low, rpm_top, gas_cmd)
```

(giving `5,485` falling to `2,017` rpm at full throttle on the R34, matching Scenario A's measured `5,874 -> 3,562` rpm launch trajectory; static inspection also notes a boosted-vs-NA upper-target branch using `clamp(redline * 0.95, idle, max_angvel)` vs `lerp(redline, max_angvel, 0.30)` blended toward `idle + 0.20 * (redline - idle)` over `tau`, whose exact selection condition vs `StartRPM` is noted in Unknowns).

- **Exit to `clutch_out` (state `6`):** if `omega_avg * gear_ratio * final_drive > target_rpm` AND `slip_avg < 0.7`, transitions to state `6`. (A brake above `0.1` returns to open.)
- **Otherwise clutch rate (`e = 1 - c`, where `c = 1` is open and `e = 1` is locked):**

```text
d(c)/dt =  53.0 * (target_rpm - (omega_eng + 0.04 * d(omega_eng)/dt)) / target_rpm
d(e)/dt = -53.0 * (target_rpm - (omega_eng + 0.04 * d(omega_eng)/dt)) / target_rpm
```

So the clutch **opens** (`d(c)/dt > 0`, `d(e)/dt < 0`) when the engine is below `target_rpm` and **closes** (`d(c)/dt < 0`, `d(e)/dt > 0`) when it is above. Crucially, the normalization denominator is **`target_rpm`**, not `redline` (`RedlineRPM`). An implementation that divides by `redline` under-scales clutch engagement rate whenever `target_rpm < redline`, directly distorting Scenario B's reverse launch and engine RPM rise.

**Reverse selection and pedal swap (confirmed).** Active in Automatic (`Shifting == 0`), when gearbox state `!= 8` (parked/frozen) and `gear != 9` (neutral):

1. **Forward to Reverse transition (`gear != 0`)** triggers only when **all four** conditions hold simultaneously:
   - `v_fwd < MaxForwardVelShiftReverseMPH * 0.44704` (`15.0 mph = 6.7056 m/s`);
   - `|v_fwd| < MaxForwardSpeedMphToAutoEnterReverse * 0.44704` (or reverse-latch flag already set);
   - `brake_in > 0.5` AND `gas_in == 0.0`;
   - Reverse-hold timer `> ShiftReversePause` (`0.0 s` default).
   On transition: sets `target_gear = 0` (Reverse), `gearbox_state = 0`, `c = 1` (`e = 0`, clutch unlocked for reverse), and `pedal_swap = 1`.
2. **In Reverse (`gear == 0`) with `pedal_swap == 1`:** while `brake_in > 0` and `gas_in == 0`, swaps commands **upstream** of control smoothing: `gas_cmd = brake_in`, `brake_cmd = 0.0` (re-exiting to `gear = 1`, `clutch_in` state `3` when latch clears or `gas_in > 0` / low-speed hold expires). For non-AI drivers, `AccelDelaySpeed = 5.0 /s` and `BrakeDelaySpeed = 20.0 /s` smoothing runs **after** the swap.

**Manual with Clutch (`Shifting == 2`, confirmed).**

1. **Pedal torque engagement curve:** given clutch pedal travel `c_pedal` (`0 = released`, `1 = fully pressed`), the effective clutch factor is:

```text
f_clutch = clamp((1 - c_pedal - ClutchPedalDistBeforeTorqueStarts)
                 / (1 - ClutchPedalDistBeforeTorqueStarts), 0, 1) ^ ClutchTorqueCurveExponent
```

2. **Shifting without clutch (`clutch_in <= 0.8`):** flags `shifted_without_clutch`, adds `ShiftWithoutClutchDamageAmount` mechanical damage to the transmission, replaces fast `ClutchMaxVel` engagement rate with slower `ClutchVelShiftWithoutClutch`, and bypasses the automatic launch clutch controller.
3. **Stall and clutch-kick:** when stalled/stopped in gear with clutch engaged and RPM below the idle threshold, a stall timer accumulates until exceeding `ClutchStallTimeout`, transitioning to stall recovery / state `1`. Clutch-kick behavior is emergent: the driveline unlocks whenever `|omega_eng - omega_driveline|` exceeds the lock threshold or the clutch pedal depresses, allowing `omega_eng` to flare free and dump kinetic energy into the driveline through `f_clutch`.

Measured on the R34 at full throttle (scenario A, sim time from the
launch, gas > 0.05):

| t (s) | km/h | State | c | Engine rpm | Clutch output rpm | Rear slip | Front slip |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0.0 | 0.0 | open | 1.00 | 791 | 0 | 0.00 | 0.00 |
| 0.3 | 0.4 | open | 1.00 | 2,395 | 44 | 0 | 0 |
| 0.5 | 0.6 | open | 1.00 | 4,857 | 71 | 0 | 0 |
| 0.6 | 2.1 | launch | 0.65 | 5,874 | 353 | 0.21 | 0.13 |
| 0.7 | 5.7 | launch | 0.43 | 5,334 | 929 | 0.73 | 0.22 |
| 0.9 | 12.7 | launch | 0.58 | 4,623 | 1,525 | 0.32 | 0.11 |
| 1.1 | 19.2 | launch | 0.53 | 4,203 | 2,291 | 0.45 | 0.13 |
| 1.3 | 25.8 | launch | 0.56 | 3,726 | 3,018 | 0.39 | 0.12 |
| 1.4 | 28.9 | launch | 0.54 | 3,562 | 3,320 | 0.29 | 0.09 |
| 1.5 | 31.1 | clutch out | 0.25 | 3,535 | 3,530 | 0.23 | 0.12 |
| 1.6 | 33.1 | engaged | 0 | 3,776 | 3,776 | 0.22 | 0.06 |
| 2.0 | 42.6 | engaged | 0 | 4,867 | 4,867 | 0.23 | 0.07 |
| 2.5 | 54.0 | engaged | 0 | 6,146 | 6,146 | 0.20 | 0.06 |
| 3.0 | 64.4 | engaged | 0 | 7,276 | 7,276 | 0.16 | 0.06 |

(Slip is the mean normalised slip ratio of the axle.) The clutch stays
fully open for 0.5 s while the engine revs to `StartRPM`; the car only
creeps on the grade. The launch then holds the engine 80 to 100 rpm above
the falling target with c between 0.43 and 0.58, the rears slipping at
0.2 to 0.47 (peaks of 0.72 and 0.86 on single wheels near 0.7 s). At
about 1.42 s and 29.6 km/h the clutch output speed passes the target
(3,394 against 3,364 rpm) and the clutch closes over `ClutchOutTime`, locked
by 1.58 s at 32.7 km/h. The oracle trace's engine-load field (`clamp(T_engine / T_wot_peak, -1.0, 1.0)` when `T_engine >= 0`, normalized against the peak boosted full-throttle torque, `397.6010` N·m on the R34 matching `Data_Car.SimPeakTorque * 100`, rather than the unboosted `TorqueScale`, and `clamp(T_engine / |T_closed_peak|, -1.0, 1.0)` when `T_engine < 0`) reads 0.3 at 0.1 s, 0.6 at 0.2 to 0.3 s, 0.83 at 0.5 s and 1 by 0.9 s, matching the turbo spool-up lag ODE building boost (confirmed).

**Up-shift.** The automatic box requests a shift (engaged to clutch
in) when the engine passes about 0.945 × `RedlineRPM`. On the R34
(`RedlineRPM` 8,000) the body traces of four runs (the lap run and
three straight-line runs) put 13 of 14 requests at 7,560 to 7,600 rpm
in first and second and 7,615 to 7,620 rpm in third; why third asks
about 40 rpm later is open. The 14th, 7,457 rpm in second, came as the
car left the asphalt in scenario A's run. Earlier text gave 7,680 rpm, which no
body trace shows. Whether a lift or the brake blocks or withdraws a
request is not established: two requests on the lap read a gas word of
0, but those may be the cleared control words of "Files and format", and
under braking the engine falls away from the threshold, so the case
does not arise. On the R34 (three runs, within 0.02 s): request at
3.20 s (68.5 km/h, 7,573 rpm); clutch in for 0.17 s with the throttle
closed, so the engine brakes (this is the power cut); gear change for
0.18 s, the gear number changing at its end, 3.55 s, which is the time
scenario A quotes; rev-match 0.05 s; clutch out 0.30 s, locked at
3.91 s, full power again by about 4.0 s.

**Braking.** The clutch stays locked under the brake; the box shifts
down and, near the stop, into reverse.

**Down-shift under braking.** With the brake on, the box requests the
next lower gear when the clutch output speed times the ratio step
(lower gear ratio over current) falls to about 6,400 rpm: the speed the
engine would turn in the lower gear. Measured on the R34: 6,310 to
6,525 rpm over eight braking downshifts in the lap run (the race lap and the AI's flying laps after it; 3→2 and 4→3, brake
0.14 to 0.48), 6,420 rpm on a 0.37 pad brake (2→1), and 5,560 rpm on a
full press, where the locking fronts pull the clutch output speed down
faster than a step, which does not explain the whole 840 rpm gap (open).
6,400 is both 0.8 × `RedlineRPM` and
`FullThrottleShiftDownSafetyScale` (0.85) × the up-shift speed; one car
cannot tell the two apart (probable). Every braking downshift in the
traces had the brake above 0.04 at the request; a downshift with the gas
held is a separate case (one was seen off the asphalt at full throttle,
3→2 at 3,766 rpm, rule open). On the lap the AI's first stop runs so:

| t (s) | Event | Speed | Engine | Brake |
| --- | --- | --- | --- | --- |
| 10.55 | gas lifts, third gear | 40.5 m/s | 7,142 rpm (peak) | 0 |
| 10.70 to 11.30 | braking in third, clutch locked | 40.6 → 31.9 m/s | 6,970 → 4,970 rpm | 0.21 → 0.45 → 0.40 |
| 11.71 | 3→2 requested | 28.6 m/s | 4,507 rpm (6,313 in second) | 0.35 |
| 12.05 | gear becomes 2 | 24.9 m/s | 3,748 rpm | 0.24 |

Third never reaches the up-shift threshold in this zone, so an engine
that shifts 3→4 there has the threshold too low.

The rest of the stop:

- On the R34 the 2→1 downshift starts 0.18 s after the press (75 km/h,
  3,570 rpm) and runs the same states as an up-shift: the gear becomes
  1 at +0.50 s (59.8 km/h), the rev-match blips the engine to about
  5,500 rpm, and the clutch is locked again at +1.02 s (36.7 km/h).
- With the brake held and the speed below
  `PhysicsSettings.ini` `MaxForwardVelShiftReverseMPH` (15 mph,
  24.1 km/h), the box selects reverse (clutch open), and the pedals swap:
  the brake pedal becomes the reverse throttle and the wheel brakes
  release. On the R34 this came at 22.8 and 23.0 km/h in the two stops,
  1.31 to 1.36 s after the press. The car then coasts for about 0.39 s
  while the engine revs, a reverse launch spins the rears backwards, and
  the clutch locks near 4 km/h, which stops the car 2.57 to 2.65 s after
  the press.

### Brakes

| Quantity | Column of `List_UpgradeBrakes` | Unit and rule |
| --- | --- | --- |
| Brake torque | `BrakeTorqueSlider` with `GameFrictionScaleBraking`, `BrakeBiasSlider` and `BrakeBiasOffsetRear` (0.03) | **confirmed:** physics uses only `BrakeTorqueSlider`, `BrakeBiasSlider`, `BiasHandbrake`, `GameFrictionScaleBraking`, `BrakeBiasOffsetRear = 0.03`, and garage `Tuning_Brake` (`BrakeTorqueSlider` and `BrakeBiasSlider` over `[0, 1]`, `BiasHandbrake` over `[TuneHandbrakePressureMin = 0, TuneHandbrakePressureMax = 5.5]`). `FrontBrakeSize`, `RearBrakeSize`, `FrontCaliperPistons`, `RearCaliperPistons`, `FrontBrakeTypeID`, and `RearBrakeTypeID` are used only for garage UI / PI `BrakeLevel` rating and have **zero runtime wheel torque effect**. Initialization solves steady-state peak braking deceleration `a(v) = (F_front + F_rear) / m` (m/s², tyres plus aero downforce only, **no aero drag**) and axle peak braking forces `(F_front(v), F_rear(v))` via 6 fixed-point longitudinal load-transfer iterations (using car mass `m`, static front weight fraction, wheelbase `L`, mean CoM height above ground contact patches `h_cg = 0.5 * ((R_front - hub_rest_y_front) + (R_rear - hub_rest_y_rear)) = CMHeight`, front/rear aero downforce at `v`, and each axle's peak braking tyre `mu` at half-axle load `0.5 * N_axle`). Evaluates `a_80 = max(0.0980665, a(35.7632 m/s))`, `a_200 = max(0.0980665, a(89.408 m/s))`, `a_max = max(a_80, a_200)`, and `g_max = a_max / 9.80665`. Forms optimal 80-mph front fraction `bias_opt = clamp(max(1e-4, F_front_80) / (max(1e-4, F_front_80) + max(1e-4, F_rear_80)), p_min, 1 - p_min)` where `p_min = min(BrakePressureMaxPercentFrontOrRear, 1 - BrakePressureMaxPercentFrontOrRear)`; slider bias `bias_eff = clamp(BrakeBiasSlider - 0.5 * BrakeBiasOffsetRear, 0, 1)`; and 3-point piecewise-linear `pressure_mult` on `BrakeTorqueSlider` mapping `(0.0 -> 0.0)`, `(0.5 -> 1.8181818 = 1 / 0.55)`, `(1.0 -> 4.3478260 = 1 / 0.23)`. Per-wheel `brake_const` (in trace units): front `brake_const = 4.0 * bias_opt * bias_eff * g_max * pressure_mult`, rear `brake_const = 4.0 * (1 - bias_opt) * (1 - bias_eff) * g_max * pressure_mult`. Also populates a 10-point normalized decel table `decel_table[i] = max(0.0980665, a(max(0.01, i / 0.1006621346))) / max(1e-4, a_max)` for `i = 0..9` (`0..89.408 m/s`) used by player brake speed-scaling, AI, and the 3D Driving Line. |
| Runtime brake application | `BrakeInputScale`, `List_DamageModDef 'Brakes'` | **confirmed:** for player (`AI_brake == 0`), evaluates `BrakeInputScale` piecewise-linear curve `(0, 0) -> (0.001, 0.12) -> (0.90, 0.70) -> (1.0, 0.81)` **directly with NO `/ 0.81` normalization**, multiplies by `brake_const * brake_damage_scale`, and multiplies by `decel_table_spline(v_fwd)` (Catmull-Rom interpolation of `decel_table[0..9]` over `0..89.408 m/s`; near `1.0` on low-downforce cars, scales brake authority with speed on high-downforce cars), where `wheel_brake_in` already carries per-wheel ABS release (`0` when released). AI skips `BrakeInputScale` and `decel_table_spline`: `T_brake_trace = wheel_brake_in * brake_const * brake_damage_scale`. Handbrake adds `handbrake_const * hb_gain` (`1.0` if handbrake override, `handbrake_in` if AI, smoothed handbrake for player) to `T_brake_trace`. Final wheel braking torque (N·m) opposes spin `omega` via `T_wheel_brake = -(m_kg * (g / 4) * R) * T_brake_trace * clamp(omega / pi, -1, 1)` (`g / 4 = 2.4516625 m/s²`, with **no** `surface_grip` multiplier), giving `1,201.7 N·m` per trace unit on the 1,560 kg R34 (`R = 0.3142 m`), matching the `~1,200 N·m` measured empirically. |
| Brake heating / fade | none (`List_DamageModDef 'Brakes'` only) | **confirmed absence:** no brake disc temperature or thermal brake fade model exists in FH1. The per-wheel scale is purely mechanical brake damage (`1.0` when undamaged). The `~1%` drift observed over a held 0.65 s brake pulse comes from tyre temperature / wear / pressure (`List_TireAffectCurve`) and normal-load shift, not brake heating. |
| Braking friction | `List_TireCompound.TorqueFreeLongFrictionScaleBrake` × `GameFrictionScaleBraking` | the tyre's longitudinal friction scale on a wheel whose applied torque slows it (brake, or engine braking through the driveline): 1.8 × 1.0025 = 1.805 on the R34, against the speed-blended `…Accel0`/`…Accel1` scale (1.25 to 1.15) when the wheel is driven or free. The tyre's F_x already includes the scale, and its torque on the wheel is F_x × the rolling radius with no further factor. Confirmed on one car |
| Bias | `BrakeBiasSlider` and `PhysicsSettings.ini` `BrakeBiasOffsetRear` (0.03) | fraction shifted rear by `0.5 * 0.03 = 0.015`, clamped to `[BrakePressureMaxPercentFrontOrRear, 1 - BrakePressureMaxPercentFrontOrRear]` |
| Handbrake | `BiasHandbrake` | front `handbrake_const = 0.0`; rear `handbrake_const = lerp(0, 5.5, BiasHandbrake) * grip_50mph * (1 / 9.80665)` |
| ABS | `ReleasePointABS`, `DurationABS`, `ReleasePointABSFrontNoSteer`, `…FrontFullSteer`, `…RearNoSteer`, `…RearFullSteer` | see Assists |

### Aerodynamics

Database `BodyAero*` columns (`BodyAeroLongitudinalDrag`, `BodyAeroLateralDragFront/Rear`, `BodyAeroVerticalDrag`, `BodyAeroForwardDownforceFront/Rear`) and `List_AeroPhysics` `Drag0`/`1`, `Downforce0`/`1` columns are stored in **kgf at 150 mph (`67.056 m/s`)**. Convert every DB `BodyAero*` and `List_AeroPhysics` force coefficient to SI `N/(m/s)²` by multiplying by `K_aero = g / 67.056² = 9.80665 / 4496.507136 = 0.00218094839` (`1 / 458.5161`; internally `* 0.01` into `100 N` sim units). On stock R34 (`BodyAeroLongitudinalDrag = 185.141`), `c_drag = 185.141 * 0.00218094839 = 0.403783 N/(m/s)²`.

| Quantity | Column | Unit and rule |
| --- | --- | --- |
| Body and wing drag | `Data_Car.BodyAeroLongitudinalDrag`, `Data_Car.GameDragScale`, `List_AeroPhysics` (`Drag0`/`1`, `DefaultTuneSlider`) | **confirmed:** DB values are `kgf @ 150 mph` (`* K_aero` -> `N/(m/s)²`). Decomposes chassis velocity into local forward `v_z`, lateral `v_x`, vertical `v_y`. Longitudinal drag is `-(BodyAeroLongitudinalDrag * K_aero * GameDragScale * PartDragScales * HighSpeedDrag(|v_z|) * draft_body_drag) * v_z²` opposing velocity (scalar forward helper `((BodyAeroLongitudinalDrag * DragScale * HighSpeedDrag(v)) + Wing_Drag_Front + Wing_Drag_Rear) * K_aero * max(v, 0)²`, respecting part enable flags). Active part `Drag = lerp(Drag0, Drag1, tune_slider)` and `Downforce = lerp(Downforce0, Downforce1, tune_slider)` from `List_AeroPhysics`, initialized to `DefaultTuneSlider` unless overridden by garage aero tuning `[0, 1]` |
| Lift and downforce | `Data_Car.BodyAeroForwardDownforceFront`, `…Rear`, `BodyAeroAngleZeroDownforce`; wing and bumper `List_AeroPhysics` (`Downforce0`/`1`, `AngleZeroDownforce`, `DFTorqueScaleOneSliderInput0`) | **confirmed:** DB values are `kgf @ 150 mph` (`* K_aero` -> `N/(m/s)²`): `((BodyAeroForwardDownforceFront/Rear + PartAeroDownforce) * K_aero) * pitch_aoa_factor * v_z² * draft_df_scale` relative to `BodyAeroAngleZeroDownforce` (`deg -> rad` via `* 0.017453292`), applied vertically at front and rear axle longitudinal positions (the R34's stock wing and bumper rows have zero drag and downforce) |
| Side and vertical drag | `BodyAeroLateralDragFront`, `…Rear`, `BodyAeroVerticalDrag` | **confirmed:** DB values are `kgf @ 150 mph` (`* K_aero` -> `N/(m/s)²`): lateral drag uses `(BodyAeroLateralDragFront * K_aero) * v_x²` and `(BodyAeroLateralDragRear * K_aero) * v_x²` at front/rear moments (producing lateral drag and aerodynamic yaw damping); vertical drag uses `(BodyAeroVerticalDrag * K_aero) * v_y²` opposing vertical heave |
| High-speed drag | `PhysicsSettings.ini` `HighSpeedDragSpeed0MetersSec`, `…Speed1MetersSec`, `HighSpeedDragScale0`, `…Scale1` | **confirmed:** linearly ramps from `HighSpeedDragScale0 = 1.0` at `HighSpeedDragSpeed0MetersSec = 119.3 m/s` (`266.87 mph`) to `HighSpeedDragScale1 = 1.5` at `HighSpeedDragSpeed1MetersSec = 122.9 m/s` (`274.92 mph`), clamped outside `[119.3, 122.9]` |

**Aerodynamic drafting (confirmed).** Active when follower speed `v > DraftSpeed0 = 17.8816 m/s (40 mph)`, neither car is parked/frozen, and the race/team mask permits. Let `u_v = clamp((v - 17.8816) / (67.056 - 17.8816), 0, 1)` (`DraftSpeed0 = 40 mph`, `DraftSpeed1 = 150 mph`):

- `StartZBox = 5.0 m` (`DraftStartZBox0/1 = 5.0`)
- `StartZFade = lerp(6.0, 9.0, u_v)` m
- `EndZFadeBox = lerp(30.0, 60.0, u_v)` m
- `StartXFade = 1.0 * leader_width`, `EndXFade = 2.5 * leader_width` (for `z < StartZBox`, lateral widths narrow proportionally by `z / StartZBox`).

For longitudinal gap `z = dot(pos_leader - pos_follower, fwd_follower)` (`0 < z < EndZFadeBox`) and lateral offset `|x| < EndXFade_eff`:

```text
w_z = clamp((EndZFadeBox - z) / (EndZFadeBox - StartZFade), 0, 1)
w_x = clamp((EndXFade_eff - |x|) / (EndXFade_eff - StartXFade_eff), 0, 1)
d   = the largest w_z × w_x over all leading cars
```

The HUD/skill drafting score tracks `|F_downforce_saved| * 1.0 + |F_drag_saved| * 0.0` (`DraftFollowingFormulaDownforceWeight = 1, DragWeight = 0`), mapped `[0, 1000]`. Drag and downforce multipliers apply multiplicatively as `scale_eff = 1.0 + d * (lerp(scale_40mph, scale_150mph, u_v) - 1.0)`:

| Role | Parameter | 40 mph (`17.88 m/s`) | 150 mph (`67.06 m/s`) |
| --- | --- | --- | --- |
| Follower | Front / Body / Rear Drag | `0.93` | `0.72` (`-28%` drag) |
| Follower | Front Downforce | `0.93` | `0.47` (`-53%` front DF) |
| Follower | Rear Downforce | `0.97` | `0.61` (`-39%` rear DF) |
| Leader | Front / Body / Rear Drag | `0.96` | `0.96` (`-4%` drag) |
| Leader | Front / Rear Downforce | `0.99 / 0.95` | `0.99 / 0.95` |

### Steering

| Quantity | Column of `Data_Car` | Unit and rule |
| --- | --- | --- |
| Lock | `SteerMaxAngle`; `SteerMaxAngleFiltered` | degrees at the road wheels; the filtered lock is the one the default (assisted) steering uses, probable |
| Steering rates | `SteerMaxAngVelTurning`, `SteerMaxAngVelStraighten`, `SteerAngVelCountersteer`, `SteerAngVelDynFindPeak`, `SteerAccelTimeToMaxRate` | degrees per second, seconds |
| Speed sensitivity | `SteerSpeedSensitiveMaxGees`, `…MinMaxAngle`, `…SlowSpeed`, `…FastSpeed`, `…FastRateScale` | see Assists |
| Rear grip fix | `FixListingRearFricScale`, `FixListingNormSlip0`/`1`, `FixListingSteerAngle0`/`1` | a rear lateral-grip multiplier, see the tyre model |
| Ratio | none | the game steers the road wheels directly; there is no steering-wheel ratio column |

### Files in the car's archive

`media/cars/<MediaName>.zip` holds `physicsdefinition.bin` (2,400 bytes on
the R34) and `Physics/MAXData.xml`. `MAXData.xml` holds the wheelbase,
track and ride heights (the same as `Data_CarBody`) and the collision
bounding box and spheres; `physicsdefinition.bin` holds the same kind of
sphere list in binary. They describe the car's collision shape, not its
dynamics, and the M3 drive on flat ground does not need them. Their
layout is open (the collision spec).

### Global settings

`media/physics.zip` member `PhysicsSettings.ini` holds the game-wide
tunables as `Section\Key value` lines. The ones this spec uses are named
where they apply. `CarPhysicsUpdateHz` is the substep rate (below).
`CarGravityScale`, `AirbornGravityScale` and `PerTireOffGroundGravityScale`
scale gravity on the car (on the ground, in the air, and per wheel off the
ground).

## Tyre model (item 5)

### Inputs and outputs

Per wheel in contact, once per substep:

| Input | Meaning |
| --- | --- |
| Load N | the wheel's normal load from the suspension (force) |
| Contact velocities | the ground's velocity at the contact patch along the wheel's heading (v_x) and across it (v_y), and the slip velocity: the wheel's surface speed ω·r − v_x |
| Surface | the surface index under the wheel (the surface spec's table) |
| Wheel | which axle (front or rear) and the car's scales below |

The outputs are the longitudinal and lateral forces at the contact patch,
an aligning torque, and the wheel's slip state (which the ABS, traction
control and the HUD read).

### Slips

- **Slip ratio** σ = |ω·r − v_x| / max(|v_x|, v_min), with a small v_min
  floor at standstill.
- **Slip angle** α = atan2(|v_y|, |v_x|), where v is the velocity of the
  body at the wheel's contact point (the body velocity plus the angular
  velocity × the arm), v_x its part along the wheel's forward axis and
  v_y its part across it in the contact plane. The forward axis is the
  road wheel's: it includes the steer angle and the inner wheel's extra
  lock, and no toe (the fronts read 41.85° × steer within 0.06°, the
  rears 0°). The code works in radians; the curve axis below is in
  degrees. Rebuilt this way from the body state, the angle matches the
  tyre's own within 0.02° to 0.1° (median) on all four wheels. Below
  about 1 m/s the angle is blended towards a linear term in v_y, and at a
  near standstill it is that linear term only, so the force fades
  smoothly instead of jumping.
- **Normalised slips:** s_x = σ / σ_peak(N) and s_y = α / α_peak(N), so
  1 is the peak of each curve.
- **Combined slip:** s = max(√(s_x² + s_y²), 10⁻⁴). This is a friction
  circle in normalised slip.

Signs follow the velocities; the forces oppose the slip.

### Curves and where they live

The longitudinal and the lateral curve each come from one
`List_TireFrictionMultiCurve` row (the compound's
`FrictionMultiCurveLongitudinalID` and `FrictionMultiCurveLateralID`):

- `TireFrictionCurveID0` is the curve at the light load `MinLoadCurve`,
  `TireFrictionCurveID1` the curve at the heavy load `MaxLoadCurve`. The
  loads are in kilograms-force (the same pair on every row: 10.2 and
  1,019.7 kgf, which is 100 N and 10 kN). Between them the curves are
  blended linearly by load in kgf, and outside they hold the end curve.
  The force itself takes the unclamped load (the outer front reached
  11.9 kN in the lap's first corner); `LoadClamp` (5,000 kgf) is out of
  reach.
- Each curve's values are multiplied by its row's
  `List_TireFrictionCurve.FrictionScale` (on the R34's lateral row 1.09
  for the light-load curve and 0.86 for the heavy one, so grip falls with
  load; longitudinal 1.14 and 0.98), and the blended value by a tyre-width
  scale: `List_TireCompound.TireFricScale0` at `TireFricWidth0` to
  `TireFricScale1` at `TireFricWidth1`, linear in the tyre's width in mm
  (`Data_Car.FrontTireWidthMM`, `RearTireWidthMM`), clamped, probable.
  On the R34 (245 mm, 0.8625 at 150 to 1.2 at 650) it is 0.9266.
- A `List_TireFrictionCurve` row is `NumCurveValues` (100) friction values
  `v0`…`v99` at evenly spaced slips from 0 to `MaxSlip`: slip ratio for the
  longitudinal curve, slip angle in degrees for the lateral one. The values rise from 0 to a peak of 1.0 and fall off past it.
- **Peak slip:** the slip of a curve's largest sample, blended by load
  like the values, and scaled by the sidewall factor below. This gives
  σ_peak(N) and α_peak(N).
- **Sidewall factor:** the sidewall height h = tyre width × aspect / 100
  (from `Data_Car.FrontTireWidthMM`, `FrontTireAspect` and the rear pair)
  maps through `PhysicsSettings.ini` `SidewallScalePeakSA`
  (`TireSidewall0`, `TireSidewall1` in metres to
  `TireSidewallScalePeakSASR0`, `…SASR1`), clamped at the ends. The factor
  scales the peak slips and the curve's slip axis together, so a taller
  sidewall stretches the whole curve. The lateral peak is then clamped to
  `TireClampHeavyPeakSALow`, `…High` (degrees), probable.

### Force

```text
mu_x = curve_x( s · σ_peak(N), N )      the longitudinal curve at the combined slip
mu_y = curve_y( s · α_peak(N), N )      the lateral curve at the combined slip

F_x = mu_x · (s_x / s) · N · k_x        each direction takes its share of the circle
F_y = mu_y · (s_y / s) · N · k_y
```

curve(x, N) reads both load curves at slip x (on the stretched slip axis),
each times its `FrictionScale`, blends them by load and multiplies by the
width scale (see "Curves and where they live"). N is the wheel's whole
normal load: spring, damper and anti-roll bar. The scales are products:

| Scale | Longitudinal k_x | Lateral k_y |
| --- | --- | --- |
| Surface friction | the surface's `FrictionScale` (1 on asphalt, 0.95 on dirt) | same |
| Body | `List_UpgradeCarBodyChassisStiffness.FrontLongFrictionScale` / `RearLongFrictionScale` | `…FrontLatFrictionScale` / `RearLatFrictionScale` (0.985 and 0.9925 on the R34) |
| Compound | under drive, `List_TireCompound.TorqueFreeLongFrictionScaleAccel0` at `…AccelSpeed0` m/s to `…Accel1` at `…AccelSpeed1`, clamped (the trace reads 1.15 above 15 m/s); on a wheel whose torque slows it, `TorqueFreeLongFrictionScaleBrake` × `GameFrictionScaleBraking` (see Brakes) | `List_TireCompound.TorqueFreeLatFrictionScale` (1.8 on the R34's compound), confirmed. The tyre reads one value for the car and checks that the four wheels agree |
| Off-road | none: `sigma_peak_eff = sigma_peak * (1.0 + OffRoadness * 0.0) = sigma_peak` (longitudinal peak slip ratio does **not** shift on dirt) | none |
| Rear | the surface's `RearGripMultiplier` (1 on asphalt, 0.93 on dirt) on the rear wheels | the same, and on the rear wheels the `Data_Car.FixListing*` multiplier below |
| Handbrake | the surface's `HandbrakeGripMultiplier` on the rear wheels while the handbrake is held | same |
| AI grip | a factor on both forces written by the AI controller; on the oracle lap only its dirt term was non-zero (rule in "What the AI's controls mean") | 1 (probable: every writer is AI controller code) |
| Misc | a constant near 1 (1.01 on the R34; the source is not identified) | same |

**Rear-grip fix.** On each rear wheel the lateral force is multiplied by
g + d × (1 − g). g is `FixListingRearFricScale` (1.35 on the R34) while
the normalised slip angle |s_y| is at most `FixListingNormSlip0` (0.5),
falls linearly to 1 at `FixListingNormSlip1` (1.0) and is 1 beyond. d is
0 while the absolute road-wheel steer angle is at most
`FixListingSteerAngle0` (0.5°), rises linearly to 1 at
`FixListingSteerAngle1` (1.0°) and is 1 beyond. So a rear tyre at a small
slip angle has 35 % more lateral grip while the front wheels point within
0.5° of straight, and none of it once they are turned past 1°. Confirmed:
with it, near-straight rear wheels rebuild within 2 % on 99 % of 3,325
lap samples and 329 no-AI samples.

**Off-road surfaces (confirmed).** A surface with `OffRoadness` (`[0, 1]`) leaves the longitudinal peak slip ratio unchanged (`sigma_peak_eff = sigma_peak * (1.0 + OffRoadness * 0.0)`), and moves the lateral peak slip towards its `OffRoadDryPeakSA` (degrees, not stretched by the sidewall): `alpha_peak = alpha_peak,road + OffRoadness * (OffRoadDryPeakSA - alpha_peak,road)`, 18° on dirt (`OffRoadness` 1). The normalised angle `s_y` and the combined slip use that peak, but the curve is still read at `s * alpha_peak,road`. So on dirt the same slip angle gives a smaller `s` and less force; with `FrictionScale` and `RearGripMultiplier` that is the whole dirt rule for the lateral force (confirmed on the lap's dirt samples). No separate off-road tyre curve is selected (`MinimumArcadeGripValue`, 0.3 on dirt, blends toward an arcade clamp only if configured above the curve, which on the R34 gives the same values). In addition, **RWD Launch Assist** (`EnableRWDLaunchAssist`) damps longitudinal slip ratio on RWD vehicles below speed threshold (`~5..11 m/s`) when longitudinal slip exceeds `1.7`. The surface table itself is the surface spec's.

**A rear tyre on dirt** (Q40, 2026-11-21). No separate off-road curve acts
on the R34 (the arcade blend gives the same values): its rear on dirt is its asphalt curve, read with the rule
above and scaled by the surface. With OffRoadness 1, OffRoadDryPeakSA 18°,
FrictionScale 0.95 and RearGripMultiplier 0.93:

```text
asphalt:  s_y = α / α_peak,road(N)      μ_y = curve(α, N)
dirt:     s_y = α / 18°                 μ_y = curve(α · α_peak,road(N) / 18°, N) × 0.95 × 0.93
F_y = μ_y · (s_y / s) · N · (the other scales of "Force", the AI's grip factor included)
```

So on dirt the slip axis is stretched by 18° / α_peak,road (2.0 to 2.4 on
the R34's rear), the peak moves to about 18°, and the peak force falls by
0.88. α_peak,road is the load-blended, sidewall-stretched peak (7.6° to
8.8° on the R34's rear). Rear F_y / N with every scale of "Force" except
the AI factor and the rear-grip fix (off once the fronts are turned past
1°), from the compound-5 curves:

| Load | Surface | Peak F_y / N | at α | F_y / N at 1.5° | 2° | 3° | 5° | 9° | 17° |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 2.0 kN | asphalt | 1.75 | 8.8° | 0.78 | 0.97 | 1.26 | 1.61 | 1.74 | 1.68 |
| 2.0 kN | dirt | 1.54 | 16.5° | 0.43 | 0.54 | 0.73 | 1.04 | 1.40 | 1.54 |
| 5.0 kN | asphalt | 1.63 | 8.2° | 0.80 | 0.98 | 1.24 | 1.53 | 1.62 | 1.53 |
| 5.0 kN | dirt | 1.44 | 16.7° | 0.42 | 0.52 | 0.70 | 0.99 | 1.31 | 1.44 |
| 6.5 kN | asphalt | 1.57 | 7.6° | 0.81 | 0.98 | 1.23 | 1.50 | 1.56 | 1.45 |
| 6.5 kN | dirt | 1.39 | 16.1° | 0.42 | 0.51 | 0.69 | 0.96 | 1.26 | 1.39 |

At the slips of a fast corner (2° to 3°) a rear on dirt gives about 0.55
of the asphalt force. The same law, fed the first corner's traced slips
and loads, gives the traced per-wheel F_y within 1 % on the outer wheels
and 8 to 10 % high on the inner ones, with the traced s_y to three digits.
The surface's `VelDepFriction` lateral term (0.35 on dirt, "Surface drag")
is not in these numbers; its size on dirt is open.

The **AI's grip factor** (rear 1 + 0.55 k, "What the AI's controls mean")
then multiplies all four wheels, the ones on asphalt too, whenever any
wheel is on dirt. It is the car's own state: k follows its own surfaces,
speed, yaw rate and time on dirt, so a car on another line than the
oracle's gets another factor. Rear slip needed in a steady corner on the
R34 (rear axle force m · a_lat · a / L; load transfer of "Load transfer
in the corner"; slips past the peak shown as none):

| a_lat | Both rears on asphalt | Outer rear on dirt | Both rears on dirt |
| --- | --- | --- | --- |
| 12 m/s², factor 1 | 2.9° | 5.7° | 7.2° |
| 13.5 m/s², factor 1 | 3.7° | 8.1° | 10.0° |
| 13.5 m/s², factor 1.2 | 2.6° | 5.1° | 6.4° |
| 15 m/s², factor 1 | 4.8° | none | none |
| 15 m/s², factor 1.2 | 3.2° | 6.7° | 8.1° |

**Check against the oracle's 622 to 647 m** (left turn, the left wheels
on dirt: the inner rear on 80 % of the samples, the outer rear on 12 %;
the AI factor 1.20 on the rear). With the kinematic rear slip of "Check:
speed in a full-throttle corner" (1.34°, median) and estimated loads, the
law gives 0.59 of the rear axle force the lateral acceleration needs. On
the asphalt either side the same method gives 0.72 (600 to 622 m) and 0.95
(647 to 662 m), so the kinematic slips read low by a varying amount and
the check only supports the rule; it does not confirm it. Without the AI
factor the dirt stretch gives 0.49, and with the dirt wheels counted as
asphalt 0.56. So the oracle loses about 12 % of its rear's force at a given
slip by having its lightly loaded inner rear (about 1.7 kN) on dirt, and
the factor's 1.20 on all four wheels more than returns it. That is why its
rear stays at a low slip there. An outer rear on dirt (about 4.8 kN) with
the factor at 1 (a pad player) combines dirt's `FrictionScale * RearGripMultiplier` (`0.95 * 0.93 = 0.8835` peak grip) with `alpha_peak` stretching to `18 deg` (`~2.0..2.4x` wider slip-angle scale), losing ~45 % of low-slip cornering stiffness (`2..3 deg`) and ~35 % lateral force even before `VelDepFriction` damping (which only opposes `v_y` rather than generating cornering force at small slip). At 13.5 to 15 m/s² it needs 8° or more, at or past the dirt curve's knee, so the rear steps out.

**Not seen.** A further multiplier on both forces applies only when a
dynamics byte is clear and a wheel word passes a threshold. The byte is 1
on the lap and 0 in pad runs, but the forces rebuild without the
multiplier in both, so it was never active here.

Temperature, pressure, wear and camber act through `List_TireAffectCurve`
rows named by the compound (`AffectCurve…ID`) and the `PhysicsSettings.ini`
`TempAffectFrictionScale`, `PressureAffectFrictionScale`,
`WearAffectFrictionScale`, `CamberAffectFrictionScale` switches. On the
R34's drive they stay within 1 % of 1 (the lateral scale read 0.982 to
0.9925). For M3 an implementation may leave them out.

### Force direction, surface drag and cornering drag

**Direction (confirmed).** The tyre works in the wheel's own frame: two
axes in the contact plane, the road wheel's heading (steer and Ackermann
included) and the axis across it. The contact velocity is split on these
two axes to give v_x and v_y for the slips, and the force applied to the
body is F_x along the heading plus F_y along the cross axis, on the same
two axes. The lateral force is therefore perpendicular to the wheel's
heading, not to the contact-patch velocity, and it has a component
against the motion:

```text
drag share of one wheel   = |F_y| · sin α      (against the contact velocity)
cornering drag of the car ≈ Σ |F_y,i| · sin α_i / m  ≈  a_lat · (w_f · sin α_f + w_r · sin α_r)
```

w_f and w_r are the axles' shares of the lateral force (b / L and a / L
in a steady turn). Evidence: the data flow of the wheel step (the same two
axes decompose the velocity and build the force vector), and the oracle
lap, where the measured cornering drag is 0.7 to 1.0 of this prediction
(see "Check: speed in a full-throttle corner"). A force across the
contact velocity instead would leave no cornering drag beyond the
longitudinal slip losses, which the lap rules out.

**Combined slip** is the friction circle in normalised slip of "Slips"
and "Force". In the curves' near-linear part (s below about 0.5) μ(s) is
about proportional to s, so F_x ≈ μ'·s_x·N whatever s_y is: at the
oracle's cornering slips the lateral slip takes almost nothing from the
drive force. No further induced-drag term was found.

**Surface drag (`VelDepFriction`, confirmed structure).** Immediately after the tyre force calculation, each grounded wheel adds pure velocity-opposing forces along the wheel's local axes using the surface's 16 `Friction/VelDepFriction` floats (`VelPeak0`, `VelPeak`, `LateralCoeff0`, `LateralCoeff`, `LongCoeff0`, `LongCoeff`, and the secondary ramp columns):

1. Evaluates speed-dependent ramps:
   - **Longitudinal channel** reads local contact longitudinal speed `|v_x|`.
   - **Lateral channel** reads local contact lateral speed `|v_y|` (with `0.25 * (|v_x| - 4.0)` clamped `[0, 1]` cross-blending longitudinal roll damping).
2. Normal-load multiplier: `load_scale = tire_load_scale * WearAffectFrictionScale * k_abs_off`, where `k_abs_off` is `ABSOffBrakingFrictionScale` (1.05) while braking with ABS off and 1 otherwise (`omega * v_x >= 0` selects the forward-spin load scale, `omega * v_x < 0` the reverse-spin load scale).
3. Target `VelDep` coefficients (`mu_vd_long`, `mu_vd_lat`) are scaled by `load_scale * N` and **rate-limited** per tick by `MaxVelDepCoeffVel * dt`.
4. **Sign and application:** added opposing local wheel contact velocities: `F_x += -sign(v_x) * coeff_long * N`, `F_y += -sign(v_y) * coeff_lat * N`.

| Surface | `VelPeak0`..`VelPeak` | longitudinal | lateral |
| --- | --- | --- | --- |
| Asphalt | 0 to 8 m/s | 0 to 0.01 | 0 to 0.03 |
| Dirt | 0 to 35 m/s | 0 | 0 to 0.35 |

On asphalt the longitudinal part is a rolling resistance of `0.01 * N` (`~150 N` on the R34; the drag fit's `c0` is ~240 N), independent of lateral load transfer because the four loads sum to the car's weight. The lateral part acts across the heading like `F_y`, so only its `sin(alpha)` share (`< 0.002 g` on asphalt) slows the car. The trace's `F_y` is rebuilt within 2 % without this term, so the traced force excludes it.

### What was checked

Against the R34's oracle traces (stock compound 5):

| Check | Result | Confidence |
| --- | --- | --- |
| Curve value, both directions | the load-blended, sidewall-stretched curve with each row's `FrictionScale` and the width scale gives the traced μ to four digits on 1,760 longitudinal and 1,000 lateral wheel samples, asphalt and dirt; without the width scale the ratio is a constant 0.9266 | confirmed |
| Longitudinal force | F_x = μ_x × N × the compound scale × the misc scale × the affect scale, exact to the printed precision | confirmed |
| Sidewall factor | 1.27 on the R34's tyres, applied to both the peak slips and the curve's slip axis; the lateral peak rebuilt from the curves is within 0.4 % of the traced one | confirmed |
| Lateral force | rebuilt from the rebuilt slip angle, the slip ratio and the load: within 2 % of the traced F_y on 95 % of the oracle lap's 28,391 wheel samples and within 10 % on 98.6 % (the rest are the AI grip factor's one-step lag and slow wheels); within 2 % on 98 % of `m3-steer-speed` and 99 % of the no-AI lap. Median ratio 1.002 to 1.004, the small excess probably the camber affect on the body scale | confirmed |
| Low-speed turn | at full lock and 2 to 3 m/s, coasting (the throttle released with the steer input, measured from 0.8 s after it), the car's path radius is 3.37 m, steady for 3 s | measured |

Earlier drafts left out `FrictionScale` and the width scale and stood a
0.915 factor in for them, and had no compound scale on the lateral force.
Their longitudinal match without the two scales was a coincidence:
1.14 × (1 − f) + 0.98 × f is about 1.076 at mid loads, and 1.076 × 0.9266
is 0.997. The missing `TorqueFreeLatFrictionScale` (1.8) halved the
lateral force (see "Check: the first corner" under the oracle lap).

### Step and rates

- **Substeps:** the per-body step clamps dt to 0.1 s and splits it into
  n = ⌈dt × 359⌉ equal substeps. 359 is `PhysicsSettings.ini`
  `CarPhysicsUpdateHz`. So the body runs at about 360 Hz: 3 substeps at
  8.33 ms, 6 at 16.67 ms (confirmed, RI-0.5).
- **Tyre calls:** each substep evaluates every wheel in contact once: four
  calls per substep with all wheels down, 1,440 a second per car. One
  contact point per wheel (confirmed, RI-0.5).
- **Order within a substep:** suspension and contact, then the tyres, then
  the drivetrain and body integration (from the data flow; the order of
  the last two is probable).

An engine can use a fixed 1/120 s outer step with three substeps, which is
the oracle's own pattern at 120 fps; RI-0.5 found the oracle deterministic
at that step.

## Assists and input shaping (item 6)

### Defaults

A new profile (`media/profileschema/ForzaProfile.sch`, "Career Assists")
starts with `Braking` 1, `Steering` 1, `StabilityControl` 1,
`TractionControl` 0 and `Shifting` 0 (values of the profile's enums). In
the seed's traces the ABS setting reads 1, the traction and stability
flags stay 0 and the gears change on their own: ABS on, traction control
off, automatic gears. M3 implements that set.

### ABS and No-ABS (confirmed)

The ABS/No-ABS regulator runs when `ABS_assist != 0` (`Braking != 2`) OR `brake >= NoABSBrakeTravel` (`0.975`):

- **Release threshold & hold duration:**
  - **AI:** `release = ReleasePointABS`, `duration = ABSDurationAI`.
  - **Player ABS On:** `release_front = lerp(ReleasePointABSFrontNoSteer, ...FullSteer, |steer|)`, `release_rear = lerp(...RearNoSteer, ...FullSteer, |steer|)`, `duration = DurationABS`.
  - **Player ABS Off (`Braking == 2`, `brake >= 0.975`):** `release = lerp(NoABSSlipDefNoSteer [1.0], ...FullSteer [0.71], |steer|)`, `duration = NoABSDisableTime` (`0.0`). In addition, when ABS is Off, tyre braking friction is boosted by `ABSOffBrakingFrictionScale = 1.05`.
- **Per-wheel cycle:** each wheel checks the five-substep mean of `norm_slip_ratio`. If `abs_timer < duration`, `abs_scale = 0`; else if `|norm_slip_ratio| > release` with matching velocity/wheel-spin direction, release (`abs_scale = 0`, `abs_timer = 0`, sets the ABS HUD flag `abs_active = 1`); otherwise linearly recovers `abs_scale` toward `1.0` proportional to `(wheel_inertia / R) * (1 / 2.45166)`.

Measured on the R34's straight stops (no steering): the fronts released at a normalised slip of −2.9 to −3.3 and the rears at −2.4 to −2.7 (the two `NoSteer` columns within the step size); each release lasted 0.045 to 0.06 s against `DurationABS`, after which the brake went straight back to 1. Over the ABS part of the stop (the press to the reverse selection) the fronts were braked on 50 to 54 % of steps and the rears on 74 to 81 %.

While the title's AI drives the car, ABS uses the single `ReleasePointABS` (`0.71` on the R34) on both axles with no steering blend and `ABSDurationAI` (`<= 1` step on the oracle lap: 149 releases at five-substep mean −0.63 to −0.86, holding the tyres near peak slip for 1.5–1.7 g stops).

### Traction control (TCS, confirmed intervention and HUD)

Active when `TCS_assist != 0` and not overridden:

1. Averages surface TCS scales over grounded driven wheels (`4` AWD, `2` 2WD).
2. **Slip target `S_target`:**
   - Base slip target `S_base`: `AssistsTCSSlipDefMoving` if `speed^2 > 0.19984475 * speed_thresh^2` (`TractionControlSpeed = 30`, AI `22`), else `AssistsTCSSlipDefTakeoff` (AI `1.0`).
   - Steering slip scaling: `lerp(1.0, TCSFullSteerSlipScale{RWD=1.1, FWD=1.2, AWD=2.0}, clamp(|mean(wheel_norm_slip_angle)|, 0, 1))` (AI: `1.3 / 1.7 / 0.71`).
   - Adds `TCSFullEffectFricDiff` (`0.25`) scaled by surface; fades with yaw angle (`YawMinAngleForTCS = 20 deg` to `YawMaxAngleForTCS = 50 deg`).
3. **Intervention factor & HUD light:**

```text
tcs_amount = clamp((avg_driven_slip - S_target) / S_max_diff, 0, 1)
```

   The HUD TCS indicator lights when `tcs_amount >= 0.1`.
4. **Two-stage physical action:**
   - **Engine torque cut:** multiplies clutch/engine torque by `(1.0 - tcs_amount)` in drivetrain distribution.
   - **Wheel speed trim:** when `avg_driven_slip > S_takeoff` (guarded on launch state `1` in the decoded wheel-trim branch), pulls driven wheel `omega` down by `(1 / I_w) * (1 - S_takeoff / avg_slip) * drive_torque_est` and updates launch target RPM.

With traction control off (the M3 default) the flag stays 0 in every oracle run. The R34's full-throttle launch takes the rear normalised slip ratio to about 0.79 and the front to 0.25 (below peak), so M3 does not need traction control.

### Stability control (STM, confirmed)

Active when `STM_assist != 0`, car moving forward (`v · fwd >= 0`), and `|v|^2 >= (StabilityManageSpeed * 0.44704 * avg_surface_scale)^2` (`StabilityManageSpeed = 30 mph = 13.4112 m/s`):

1. **Trigger:** `mean_rear_sa = 0.5 * (wheel[2].norm_slip_angle + wheel[3].norm_slip_angle)`. Thresholds: `[1.0, 2.0]` for AI, `[STMSlipMin, STMSlipMax]` for Player (`AutoSteerOverrides`).
2. **Intervention magnitude:** if `|mean_rear_sa| >= STMSlipMin`:

```text
stm_amount = clamp((|mean_rear_sa| - STMSlipMin) / (STMSlipMax - STMSlipMin), 0, 1)
```

   Sets the STM HUD light flag `= 1`.
3. **Asymmetric brake intervention:** determines oversteer side from `sign(mean_rear_sa)`:
   - Adds `+stm_amount` (clamped `<= 1.0`) to `brake_demand` on the **outside-of-slide side** (`FR + RR` when `mean_rear_sa > 0`, `FL + RL` when `mean_rear_sa <= 0`) to apply counter-yaw torque.
   - Subtracts `0.5 * stm_amount` (clamped `>= 0.0`) from the opposite side wheels' brake demand.

### Auto-Brake (`Braking == 0 / Assisted`, confirmed pipeline)

Profile `AutoBrakeOn` (`Braking == 0`) enables the auto-brake controller before the controls reach the car model. When active, it queries the racing-line lookahead target speed and injects braking demand (and throttle cut) into player controls whenever current approach speed exceeds the corner target speed.

### Steering-at-speed filter and Assisted / Normal / Simulation steering (confirmed)

Input steering dispatches by mode: pad dynamic speed-sensitive filter (pad modes), steering wheel filter (`SteeringWheelFilter`), or AI direct clamped steering angle. Profile `Steering` enum (`0 = Assisted / WithAssists`, `1 = Normal / NoAssists`, `2 = Simulation`) governs both `SteeringWheelFilter` and `FrictionTorqueMod`:

1. **Pad speed-sensitive and dynamic filter (`Data_Car.Steer*`):**
   - Queries available front cornering grip `G_avail` against current speed and surface.
   - Interpolates `u_spd = clamp((v - SlowSpeed) / (FastSpeed - SlowSpeed), 0, 1)` to narrow target angle envelope toward `MinMaxAngle` (bounded by `SteerMaxAngleFiltered` / `SteerSpeedSensitiveMaxGees`) and scales turn velocity toward `SteerSpeedSensitiveFastRateScale`.
   - Detects countersteering when steer direction opposes yaw/rear slip beyond `NormRearSlipAngleToCountersteer = 50`, engaging `SteerAngVelCountersteer` and `SteerAngVelDynFindPeak`.
   - Ramps road-wheel steering rate using `SteerAccelTimeToMaxRate` and `SteerMaxAngVelTurning` / `SteerMaxAngVelStraighten`.
2. **Steering wheel filter (`PhysicsSettings.ini`):**
   - Default filter (`Assisted`/`Normal`): linear control-scale ramp from `(Speed0 = 10, ControlScale0 = 1.5)` to `(Speed1 = 50, ControlScale1 = 3.0)`.
   - Alternate/corrected filter (`Simulation` / `Steering == 2`): `(CorrectSpeed0 = 5, CorrectControlScale0 = 1.0)` to `(CorrectSpeed1 = 25, CorrectControlScale1 = 2.5)`.
3. **`FrictionTorqueMod` (`Assisted = 0` vs `Normal = 1` vs `Simulation = 2`):**
   - **Simulation (`2`):** loads `SimulationSteering0/1` (`TurnScale = 1`, `StraightenScale = 1`, `TurnClamp = 10000`, `StraightenClamp = 10000`) — **disables artificial steering-torque clamping/damping**.
   - **Assisted (`0`) / Normal (`1`):** interpolates tables `0` and `1` by mass over `[Mass0KG = 909.1, Mass1KG = 1590.9]` and yaw alignment over `[CosYawAngle0 = 0.996194 (~5 deg), CosYawAngle1 = 0.961261 (~16 deg)]`, applying yaw restoring torque scales (`TurnScale 1.0 -> 0.7`, `StraightenScale 1.0 -> 0.8`) and torque clamps (`TurnClamp 180 -> 120` or `150 -> 100`, `StraightenClamp 145 -> 140` or `115 -> 120`), plus `FWDModifiers` (`TurnScale0 = 0.9`, clamp multipliers) for FWD cars and `OffRoadModifiers` (`Scale0 = 1.2`, clamp multipliers) when all 4 wheels are off-road.

### 3D Driving / Braking Line (confirmed)

- **Modes (`Main/SuggestedLine`):** `0 = Off`, `1 = Braking Only`, `2 = Full`.
- **Spline geometry & braking lookahead:** constructs the 3D ribbon from the track spline's nodes, centred around the car's queried spline window. Traverses lookahead spline nodes to estimate local radius of curvature `R` and lateral acceleration capacity `a_lat = mu_lat * g` (`g = 9.81 m/s²`), clamping corner speed `v_corner ~ sqrt(a_lat * R)` with safety factors (`0.8..1.01`, `1.25`, `0.9`), then integrates backward along the spline at fixed step `1 / 75 s` (`0.0133333 s`) against the car's 10-point speed-vs-deceleration table (built at car init from the car's actual tyres, mass, brakes, and aero) so `v_target` reflects the player car's real braking capability.
- **Color & opacity transitions:** for each ribbon sample, compares `dv = v_target - v_car` with `t = clamp(|dv| * 0.2, 0.0, 1.0)` over a **`± 5.0 m/s` (`± 18.0 km/h`, `± 11.18 mph`)** transition band around `v_target`:
  - **Neutral / Caution (`t = 0`, `v_car == v_target`):** Yellow `(R = 192, G = 164, B = 52)`.
  - **Too Fast / Braking (`dv <= 0`):** interpolates toward Red `(R = 192, G = 39, B = 52)`.
  - **Safe / Accelerating (`dv > 0`):** in `Full` (`2`), interpolates toward Green `(R = 44, G = 147, B = 44)`; in `Braking Only` (`1`), fades out `dv > 0` accelerating segments via alpha attenuation while keeping Yellow/Red braking zones visible.

### Throttle, brake and steering from the pad

| Stage | Source | Rule |
| --- | --- | --- |
| Deadzones | `ForzaProfile.sch` `ControllerAdvancedOptions` (`SteeringAxisDeadzoneInside`, `…Outside`, `ThrottleDeadzoneInside`, `…Outside`, `BrakeDeadzoneInside`, `…Outside`) | the axis is rescaled from the inside to the outside deadzone to 0..1 and clamped, probable |
| Throttle ramp | `PhysicsSettings.ini` `ControllerDelays\AccelDelaySpeed` | the throttle moves towards the trigger at that many full travels per second. Measured: the traced gas control's lower envelope rises at 4.9 per second, so about 0.2 s from 0 to 1. On alternate steps of the ramp the control reads 1.0 (finding "controls at step entry are not the step's input"), so take the envelope |
| Brake ramp | `ControllerDelays\BrakeDelaySpeed`, `HandBrakeDelaySpeed` | the same rule. Measured: the traced brake control reads 1.0 on the first step of a full press, but the wheels' brake value ramps 0, 0.38, 0.68, 1.0 over 0.05 s, which is `BrakeDelaySpeed` full travels per second; the handbrake rate is probable |
| Brake pedal curve | `PhysicsSettings.ini` `BrakeInputScale` (`…Input0`…`3`, `…Output0`…`3`: inputs 0, 0.001, 0.9, 1 to outputs 0, 0.12, 0.70, 0.81) | evaluates the piecewise-linear curve directly (**no `/ 0.81` normalization**, so a full press applies `0.81` of `brake_const`, confirmed). The ~1 % downward drift over a held press is tyre temperature/wear/pressure (`List_TireAffectCurve`) and normal-load shift, not brake heating. The AI skips this curve |
| Steering | `Data_Car.Steer*`, `PhysicsSettings.ini` `SteeringWheelFilter\*`, `SteerDefCountersteerRate`, `SteerDefDynSteerFindPeakRate` | see "Steering-at-speed filter and Assisted / Normal / Simulation steering" above: pad input passes through the dynamic speed-sensitive filter (`[SlowSpeed, FastSpeed]` narrowing toward `MinMaxAngle`, countersteer above `NormRearSlipAngleToCountersteer = 50`, rate-limited via `SteerAccelTimeToMaxRate`) and `FrictionTorqueMod` yaw clamps (`Assisted`/`Normal`, disabled in `Simulation`). At walking pace the full-lock path radius is 3.37 m (~41.5°). The AI bypasses this filter |
| Gears | `Shifting` 0 | automatic: it shifts up at about 0.945 × `RedlineRPM` (1→2 requested at 7,560 to 7,590 rpm and 68.5 km/h in every run) and, under braking, down when the lower gear would turn the engine at about 6,400 rpm. A shift takes about 0.70 s from the request to the clutch locking, which is `ClutchInTime` + `GearShiftTime` + `ClutchOutTime` plus the short rev-match, with the throttle cut while the clutch opens. Under braking it shifts down (2→1, gear changed near 60 km/h). With the brake held below `MaxForwardVelShiftReverseMPH` it selects reverse and the brake pedal becomes the throttle (23 km/h in both stops). See "Clutch and gearbox states" |

## Oracle comparison (item 7)

### The trace format

`--pinyon_shift_physics_trace=N` writes one JSONL event every N frames to
the session log (`<state>/logs/<session>.jsonl`), which the route runner's
`result.json` names as `event_log`:

| Field | Meaning |
| --- | --- |
| `event` | `fh1.physics_trace` |
| `frame` | the route's frame number (wall frames at the route's `# clock-hz`) |
| `t_ms` | host time in milliseconds, for routes without a fixed clock |
| `mode` | the game mode: 17 free roam, 3 a race, 20 a v4 Rally stage |
| `cars` | one entry per car in the world, joined by `|`; each entry is `index:car:driver:speed:rpm:gear:gas:brake:steer` |

In an entry: `index` is the car's place in the world's car vector, `car`
its identity (stable for the run), `driver` 0 for the player, `speed` m/s
(always positive), `rpm` the engine speed, `gear` 0 reverse, 1 to 8
forward and 9 neutral, and `gas`, `brake` (0 to 1) and `steer` (−1 to 1)
the car's control words. For a pad they hold the stick and triggers after
the deadzones and the throttle ramp, but before the brake input curve and
the steering model, which act downstream; when the title's AI drives,
they hold the AI's own output, which takes a different path (see "What
the AI's controls mean").

`tools/physics-behaviour.py summary` integrates the player's speed over
the route's fixed clock (frame / clock-hz) and reports 0-60 and 0-100
km/h from the **launch**, the first sample with gas above 0.05 at a speed
below 1 m/s, interpolated at the crossing, plus distance and top speed per
car, and the race time when a race or Rally stage finished. `compare` fails when
the player's 0-60, 0-100 or race time differs by more than 2 % (or the AI
field's mean distance by more than 3 %). The engine writes the same
events, and `compare` can compare the two files once the engine's frame
follows its sim time.

Notes for an implementation:

- The launch is the first sample with gas above 0.05, not the trigger
  press: the throttle ramp is inside the measured time.
- With N = 6 at 60 Hz a sample is 0.1 s apart.
- **Use sim time, not route frames.** A route frame is wall time at the
  route's clock, while the game's sim time per frame drifts by up to 2 %
  within a run and between runs (the runner's `wall_time_ratio` read 1.05
  to 1.11 over whole runs). The summary's 0-100 therefore varies from 5.68
  to 5.82 s between oracle runs of the same route, while the body trace's
  sim-time crossings repeat within 0.3 %. The engine writes `frame` as
  round(sim time × clock-hz), and the gate uses the sim-time numbers
  below.
- `compare` has no gate for a free-roam segment: with no Rally stage the
  race time is missing on both sides, which passes. The segment's gate
  below is therefore a separate check on the same events.

The oracle's body trace (`physics-oracle.bin`, RI-0.5) is finer: the whole
body state at every step, with the step's dt. The reference curves below
come from it.

### Scenario A: 0-100 km/h standing start

| | |
| --- | --- |
| Car | car 445 (Nissan Skyline GT-R V-Spec II, 2002), stock, as the seed `acc9-stock` has it |
| Assists | ABS on, traction control off, automatic gears (the defaults above) |
| Place | the Colorado free-roam spawn, on asphalt |
| Start | at rest, all wheels down and settled (normal loads summing to the weight), first gear, engine at idle (about 770 rpm), at world (2002.9, 143.84, 960.0) |
| Direction | along the world vector (x, z) = (0.805, −0.593), straight, no steering |
| Input | full trigger press from rest ramped at `AccelDelaySpeed = 5.0 /s` (`0.20 s` full travel `0 -> 1`), no brake, no steering (`StallRPM` idle clamp holds `omega_eng >= StallRPM` while `T_engine <= 0`). Because Scenario A measures `t = 0` at the **launch** (the first sampled step with `gas > 0.05` after trigger onset began before `t = 0`), the Scenario A trace starts at `throttle(0) ≈ 0.05` (`0.01 s` after trigger onset at `5.0 /s`) and ramps to `1.0` at `t = 0.19 s` (reproducing `2,402.9 rpm` at `0.3 s` and `4,886.2 rpm` at `0.5 s` at 359 Hz against oracle `2,395 / 4,857 rpm`; a fresh start from `throttle(0) = 0.0` at `5.0 /s` reaches `2,311.4 rpm` at `0.3 s` and `4,736.1 rpm` at `0.5 s`). The oracle route is `config/render-tests/fh1-physics-accel.fh1test` (throttle at route frame 1100) |
| Road | falls 5.1 m over the first 100 m (the profile under "Drive on analytic ground"); the car leaves the asphalt at about 110 m |

Oracle numbers (sim time from the launch, from the body trace):

| Crossing | Run A | Run B1 | Run B2 | Run C (accel route) | Distance |
| --- | --- | --- | --- | --- | --- |
| 0-20 km/h | 1.122 s | 1.126 s | 1.126 s | 1.119 s | 1.7 m |
| 0-40 km/h | 1.891 s | 1.899 s | 1.892 s | 1.893 s | 8.4 m |
| 0-60 km/h | 2.780 s | 2.788 s | 2.781 s | 2.782 s | 20.7 m |
| 0-80 km/h | 4.557 s | 4.556 s | (lifted at 79 km/h) | 4.572 s | 55.1 m |
| **0-100 km/h** | **5.837 s** | | | **5.851 s** | 87.2 m, 3.80 m lower |

What happens on the way:

- **Clutch phase:** for the first 0.5 s the clutch is open while the
  engine revs from idle to `StartRPM`; the launch controller then slips
  it, holding the engine above a falling target, until about 1.42 s and
  29.6 km/h, and it is locked from 1.58 s (32.7 km/h). The table and the
  rule are under "Clutch and gearbox states". This phase sets 0-20 and
  most of 0-40 and 0-60: an engine that locks the clutch later is slow
  there, and one that lets it bite at once is quick.
- **First gear:** rear normalised slip ratio up to 0.79, front 0.25, no
  traction-control action.
- **1→2 shift:** requested at 3.20 s (68.1 km/h); the gear number changes
  at 3.55 s, and the clutch locks at 3.91 s (see "Clutch and gearbox
  states"). Gate the gear change, not the request.
- The physics-behaviour summary of the same routes (frame clock) gives
  0-60 2.62 to 2.69 s and 0-100 5.68 to 5.82 s; do not gate on those (see
  the trace notes).

### Scenario B: a straight segment (launch, lift, brake)

Route `config/render-tests/fh1-physics-launch-brake.fh1test`: the start of
scenario A, full throttle from route frame 1100 to 1440, then full brake
until frame 1700, all on the spawn road's asphalt. The throttle takes
effect about 70 route frames after the input (a game-side delay before the
car responds, outside the gate), so the brake comes at a slightly
different speed in each run. Gate the stop from the brake onset:

| Quantity | Run B1 | Run B2 |
| --- | --- | --- |
| 0-80 km/h (sim time) | 4.556 s | (lifted at 79.4 km/h) |
| Brake onset after the launch | 4.664 s | 4.517 s |
| Speed and gear at the onset | 81.69 km/h, 2nd | 79.37 km/h, 2nd |
| Distance at the onset | 57.4 m | 54.2 m |
| Time to stop (speed below 0.3 m/s) | 2.645 s | 2.573 s |
| Stopping distance | 24.95 m | 23.63 m |
| **Mean deceleration** | **8.58 m/s²** | **8.57 m/s²** |
| ABS-active steps during the stop | 64 | 64 |

The mean deceleration is 0.87 g on a road falling about 4 % there; the
tyres themselves make about 0.91 g. The fronts reach the ABS release
point within 0.09 s of the press and the rears within 0.25 s, and the ABS
then cycles each wheel between about −3 (front) or −2.5 (rear) and near 0
until the stop (see ABS). The gearbox drops to first and then reverse on the way
(see "Clutch and gearbox states"), and the stop has two phases:

| Phase | Run B1 | Run B2 |
| --- | --- | --- |
| ABS braking, press to reverse selection | 1.355 s, 81.7 → 22.8 km/h, 12.06 m/s² | 1.313 s, 79.4 → 23.0 km/h, 11.92 m/s² |
| Reverse: coast, then reverse launch to the stop | 1.29 s, about 4.9 m/s² | 1.26 s, about 5.1 m/s² |

The first 0.2 s of the press, front left wheel of run B1 (forces in N,
normal load from the wheel block; the front right is within 5 %):

| t (s) | Brake torque value | Normalised slip | F_x | Load | F_x / load |
| --- | --- | --- | --- | --- | --- |
| 0.000 | 0 | 0.06 | +1,050 | 2,500 | (driven) |
| 0.019 | 1.66 | −0.23 | −3,400 | 2,600 | 1.30 |
| 0.034 | 2.55 | −0.63 | −5,150 | 2,900 | 1.78 |
| 0.053 | 3.70 | −1.50 | −6,070 | 3,400 | 1.79 |
| 0.070 | 3.69 | −2.37 | −7,200 | 4,200 | 1.73 |
| 0.085 | 3.69 | −3.20 | −7,200 | 4,300 | 1.68 (released next step) |
| 0.106 | 0 | −1.51 | −8,080 | 4,600 | 1.76 |
| 0.165 | 3.69 | −1.17 | −8,480 | 4,800 | 1.77 |

So the front tyre's braking F_x / load peaks at about 1.8 (the 1.805
scale included) near a normalised slip of −1 and falls slowly past it.
Its torque on the wheel, 7,200 N × 0.322 m ≈ 2,300 N·m, is well below
the brake torque (about 3,500 to 3,700 N·m by the wheel balance), so the
front locks to the release point within 0.085 s of the press, through the
brake ramp. An engine whose fronts hold at −0.3 to −0.6 under 3,900 N·m
is making about 12,000 N, about 2.7 × the load: its braking F_x is
about 1.5 × the oracle's. The rears in the same stop carry only 1,300 to
2,600 N each (the weight moves forward) and make F_x / load of about
1.8 too, −2,300 to −4,700 N.

**The rears and the driveline.** With the clutch locked (the first
0.17 s, and again after the downshift) the engine sits on the centre
differential and the rears take 70 % of its torque (see "All-wheel
drive"). As the fronts lock, the engine is pulled down from 5,660 to
4,240 rpm in 0.085 s, and its direct inertia (`0.2035 × (gear × final drive)² ≈ 14.2 kg·m²` reflected at the wheels in second, scaled via `GameTorqueScale = 0.775` in `T_drive`) plus the still-positive engine torque (the throttle ramps down) feed roughly 1,400 N·m to the rear axle (an estimate from the trace), about
the rears' own brake torque: the rears stay within 3 % of the ground
speed until 0.085 s and first reach their release point at 0.25 s,
during the clutch-in of the downshift. In the clutch-open gear change
they are free wheels, and their slip cycles between −0.7 and −2.7 with
long braked stretches, because their small load leaves the tyre torque
(900 to 1,250 N·m) not far below the brake torque (about 1,500 to
1,750 N·m). So driveline torque is part of the rears' ABS behaviour,
and the split is the same as under drive.

**Load transfer.** Wheel loads (N) and the body's pitch against the road
(degrees, nose down negative; +0.03 at rest) through the ABS phase of run
B1:

| t (s) | km/h | Gearbox | FL | FR | RR | RL | Sum | Tyre F_x sum | Pitch |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0.0 | 81.7 | engaged, 2nd | 2,490 | 2,565 | 3,634 | 3,504 | 12,193 | +6,352 | +0.68 |
| 0.11 | 78.6 | engaged | 4,588 | 4,680 | 1,755 | 1,549 | 12,572 | −22,403 | +0.01 |
| 0.20 | 74.5 | clutch in | 4,632 | 4,845 | 1,358 | 1,376 | 12,212 | −20,966 | −0.61 |
| 0.30 | 69.6 | clutch in | 5,332 | 5,399 | 1,771 | 1,578 | 14,081 | −24,474 | −1.01 |
| 0.40 | 64.9 | gear change | 5,632 | 5,955 | 2,198 | 2,072 | 15,856 | −27,867 | −0.99 |
| 0.50 | 59.8 | rev-match, 1st | 5,019 | 5,388 | 2,583 | 2,118 | 15,107 | −26,848 | −0.82 |
| 0.60 | 55.0 | rev-match | 4,657 | 4,995 | 2,574 | 2,489 | 14,715 | −25,637 | −0.74 |
| 0.72 | 49.9 | rev-match | 4,814 | 5,091 | 2,484 | 2,243 | 14,632 | −23,899 | −0.67 |
| 0.81 | 46.1 | clutch out | 4,886 | 5,268 | 2,560 | 2,346 | 15,061 | −16,926 | −0.68 |
| 0.90 | 41.8 | clutch out | 5,046 | 5,164 | 2,443 | 2,203 | 14,856 | −7,831 | −0.78 |
| 1.01 | 37.0 | clutch out | 4,813 | 5,010 | 2,393 | 2,042 | 14,259 | −15,120 | −0.83 |
| 1.12 | 32.7 | engaged, 1st | 4,942 | 5,419 | 2,507 | 2,423 | 15,290 | −19,773 | −1.01 |
| 1.20 | 29.3 | engaged | 5,141 | 5,547 | 2,446 | 2,033 | 15,167 | −15,339 | −0.94 |
| 1.31 | 25.3 | engaged | 5,220 | 5,321 | 2,709 | 2,377 | 15,627 | −27,552 | −0.93 |

(The F_x sum swings from step to step with the ABS cycle; the loads do
not.) The front pair never carries more than about 11,600 N, and the
rears keep 1,350 N or more each. Averaged over time, the front pair's
gain over its static 57.5 % share × the wheelbase (2.665 m) / the
tyres' total braking force gives the pitch arm the oracle uses:

| Window | Run B1 | Run B2 |
| --- | --- | --- |
| 0.2 to 1.3 s | 0.279 m | 0.292 m |
| 0.4 to 1.2 s | 0.255 m | 0.273 m |
| 0.2 to 0.6 s (the first dive) | 0.328 m | 0.328 m |
| 0.6 to 1.3 s | 0.248 m | 0.270 m |

So the effective arm is about **0.27 m**, a little over the dive's
first 0.4 s, not the 0.47 m of a tyre force at the contact patch and not
the 0.15 m of one at the hub. The trace does not show why (anti-dive
from the suspension geometry columns, or a force point between hub and
ground, are both possible); for M3 apply the tyres' longitudinal forces
to the body through a 0.27 m arm (measured fit, one car), which is in
the band the engine found by sweeping the centre-of-mass height. The
pitch settles at about −1° within 0.3 s and stays between −0.7 and −1.0°.

**The reverse phase.** After reverse is selected (1.36 s in B1) the
stop runs in two parts:

- A coast of 0.38 s: no brake, the clutch open, the car speeding up
  slightly (about 0.5 m/s², the grade) while the engine revs from 1,940
  rpm to `StartRPM` at the free-rev rate.
- A reverse launch of 0.91 s from 6.3 m/s at about 6.7 m/s² mean (7 to
  9.7 m/s² in its first 0.3 s): the launch controller slips the clutch
  at c 0.43 to 0.58 with the engine held near 4,300 to 5,800 rpm. The
  rears spin backwards to a normalised slip of −15, and **the fronts
  carry most of the force**: −7,000 to −12,500 N on the front pair at
  a slip of only −0.1, against −5,000 to −9,000 N on the spinning rears.
  Because the differential locking law evaluates signed `T_drive =
  GameTorqueScale * T_clutch * GearRatio0 * FinalDriveRatio < 0` in
  Reverse while `T_clutch > 0`, all three R34 differentials stay at
  `…LimitedSlipTorqueDecel = 0.0 N·m` (open). Instead, the reverse
  deceleration comes from `T_drive` acting through the open 30/70
  split (`RearToqueSplit = 0.7`) coupled via the 4×4 driveline inertia
  matrix as clutch engagement rises (`c` closing toward locked near
  4 km/h, `ClutchMaxTorque = 977.1 N·m`), while forward load transfer
  unloads the rear axle (capping rear `F_x` at −5,000 to −9,000 N and
  spinning the rears to −15 slip) and loads the front axle (sustaining
  −7,000 to −12,500 N at −0.1 slip).

The 8.57 m/s² mean depends on four exact parity points (all confirmed):

1. **Four-gate reverse entry:** Forward-to-Reverse requires `|v_fwd| < MaxForwardSpeedMphToAutoEnterReverse * 0.44704` alongside `v_fwd < 15 mph`, `brake > 0.5 && gas == 0`, and `timer > ShiftReversePause` (entering Reverse early under high forward momentum shifts engine braking and reverse launch timing).
2. **`target_rpm` launch PID normalization:** the state-1 launch clutch controller normalizes `d(e)/dt` by `target_rpm` rather than `RedlineRPM`.
3. **Unnormalized `BrakeInputScale`:** full pedal applies `0.81` of `brake_const` directly (not divided by `0.81`).
4. **Coupled 4×4 driveline & signed-`T_drive` LSDs:** Front, Rear, and Center LSD locking torques (evaluated against signed `T_drive` without `fabs`, so `T_decel` applies whenever `T_drive <= 0` in Reverse with `T_clutch > 0` or under forward engine braking) solved with `RearToqueSplit` through the coupled 4×4 driveline inertia matrix inverse.

An engine that keeps braking to the stop with the ABS alone is quicker than the oracle, so it needs the reverse selection with the pedal swap. The engine runs the same inputs and compares the stop from its own onset speed `v0`: stopping distance `v0² / (2 * 8.57 m/s²)`.

### The lap

See "Oracle lap for the M3 gate" below: a one-lap solo circuit race
driven by the title's AI, with its trace, gate and lap time.

### Drive on analytic ground (no world collision)

The engine can reproduce scenarios A and B without the world: an
analytic ground that follows the spawn road's height along the start
direction and is level across it, all asphalt (surface friction 1, no
off-road terms), no other cars.

Height along the road, relative to the launch point, from the oracle's
body trace (the car's centre of mass; the road surface follows it within
a few centimetres):

| Distance | 0 m | 10 m | 20 m | 30 m | 40 m | 50 m | 60 m | 70 m | 80 m | 90 m | 100 m |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Height | 0 | −0.44 | −0.85 | −1.24 | −1.57 | −1.80 | −2.06 | −2.58 | −3.24 | −4.06 | −5.06 m |

Interpolate linearly; the road is straight (the heading stays constant to
0.1°). A level plane is also worth running, as a sanity check, but its
times are not the oracle's: the grade gives the car about 0.4 m/s² of
free acceleration, so on the level the 0-100 comes later. Gate on the
profile.

Checks on this ground:

| Check | Oracle | Tolerance |
| --- | --- | --- |
| Static normal loads | sum to the weight, front pair 57.5 % | 1 % |
| 0-20, 0-40, 0-60, 0-80 km/h | scenario A's table | 2 % or 0.05 s, the larger |
| 0-100 km/h | 5.84 s (5.837 and 5.851 in two runs) | 2 % (5.72 to 5.96 s) |
| 1→2 gear change | 68 km/h, 3.55 s | 2 % |
| Stop from scenario B's onset speed | 8.57 m/s² mean | 2 % |
| Full-lock circle at 2 to 3 m/s (route `fh1-physics-steer`) | 3.37 m path radius | 2 % |

The turn circle's inputs: full throttle for about 0.6 s of motion, then
the gas released with full lock at about 3 m/s. The car coasts in first
with the clutch locked and no throttle, the engine idling down from
1,100 to 816 rpm, and the speed decays from 2.84 to 2.08 m/s over 3.5 s
(about 0.22 m/s²). There is no creep throttle.

## Oracle lap for the M3 gate

The plan's M3 gate compares the engine's lap with the oracle's within 2 %
(`tools/physics-behaviour.py compare`). This section gives the oracle's
lap: one clean standing-start lap of a short asphalt circuit by the stock
R34. The title's own AI drives the car, so the lap repeats. The engine
follows the oracle's line, replays its pedals by distance and steers by
pure pursuit.

### Method

| | |
| --- | --- |
| Seed | `tools/create-oracle-lap-seed.py --seed .local/render-seeds/acc9-stock --output .local/render-seeds/m3-lap-r34`. It copies the pinned seed, including its modded profile, which holds the stock R34 (car 445, `NIS_SkylineGTRVSpecII_02`), and adds the mod `m3_oracle_lap` |
| Event | the mod's database script copies festival race `FR06` into a new event `M3_ORACLE_LAP`: no other drivers, no prize, no restriction rows, one lap on track 158. A generic-activity portal at FR06's trigger enters it; the seed's car stands at that trigger, and FR06's own trigger is switched off |
| Driver | the race flow's pre-race clean-up hands the car to the title's AI (`global.enable_ai_player_car_control`, the node `create-rally-stage-seed.py --autopilot` adds). The car stays the player's car (driver type 0) with the player's physics and ABS setting |
| Route | `config/render-tests/fh1-oracle-lap.fh1test`, run hidden, with `--pinyon_shift_physics_trace=6`, `--pinyon_shift_physics_oracle=true`, `--pinyon_shift_physics_oracle_snapshot_frame=1800` and `--pinyon_shift_physics_oracle_trace_ticks=9000` (no inject frames, the game's own dt). The race loads at route frame 1780 and starts near 2750 |
| Trace | the body oracle writes the whole player body at every physics step with the step's dt (`physics-oracle.bin`). `tools/re/oracle-lap.py <run> --repeat <run> --meta <json> --output .local/re/physics/oracle-lap` resamples it at 60 Hz of simulated time |

**Simulated time** is the sum of the steps' dt, here 5 to 31 ms a step,
14.4 ms on average. t = 0 is the start signal, placed at the finish
crossing minus the race time the game reports, so the lap time equals the
race time by construction. One check is independent: the AI's gas opens
0.0035 and 0.0052 s after that t = 0, within one step of the start, so
the line crossing and the race clock agree. The race time also advances
with the race manager's own clock through the race (their difference stays
constant).

**The car under the AI is the player's car.** It keeps driver type 0,
mass 15.6 (1,560 kg) and ABS setting 1. Its launch from idle at the start
signal crosses 20, 40, 60 and 80 km/h at 1.06, 1.84, 2.73 and 4.46 s from
the gas, and 100 km/h at 5.76 s; scenario A on another road gave 1.12,
1.89, 2.78, 4.56 and 5.84 s. A control run without the AI, with the same
seed, event and grid, compares the settled body 30 steps before the gas:
of its 5,136 words, 1,057 differ from run B and 1,075 differ between runs
B and C. Only 8 words differ from B and not between B and C. Six are
last-bit rounding of rotation entries. One is a wheel's friction scale,
which changes with the wheel's state every step (finding "braking
friction scale and brake torque"). The last is a word that reads 0 under the AI, 57.0
without it and NaN in free-roam player runs; its use is unknown. No car
parameter differs, so the AI drives the player's physics (probable: one
pre-start state compared). The control run's own launch cannot be
compared, because its gas went down before the start signal (2.5 s from
gas to motion against 0.52 s). It also left the asphalt at 4.7 s with no
steering.

### The race

| | |
| --- | --- |
| Event | `M3_ORACLE_LAP`, a solo copy of `FR06` |
| Track | `Tracks` row 158, `FESTIVAL_FEST_007`: a circuit (`RibbonConfiguration` 0) at the festival site, route file `Ribbon_00/TrackRoute158.xml`; database length 1,173 m |
| Laps | 1, standing start; no checkpoints (a circuit). The route file's five `route_waypoint` transforms are for the map |
| Surfaces | asphalt (surface 0) on 92.7 % of wheel samples; the AI cuts the two slow corners over dirt (surface 1, `Dirt`) on 7.3 % |
| Distance | 1,159.4 m and 1,158.9 m along the body point's path from the grid to the finish; the grid is 12.7 m behind the line |
| Top speed | 146.8 km/h, fourth gear |

**Gate.** The start/finish line is the vertical plane through the
route file's `start_gantry_cannon_00` transform, normal to its horizontal
facing, crossed in the facing's direction. The route gives the line no
width. Measured crossings of the car's body reference point in the game
frame:

| Crossing | t | Body point | Yaw | Speed |
| --- | --- | --- | --- | --- |
| start, run B | 2.169 s | (−1802.89, 34.12, 1865.19) | −83.6° | 47.9 km/h |
| finish, run B | 38.784 s | (−1802.86, 34.12, 1865.44) | −89.0° | 137.9 km/h |
| start, run C | 2.173 s | (−1802.90, 34.12, 1865.14) | −84.0° | 47.8 km/h |
| finish, run C | 38.798 s | (−1802.86, 34.12, 1865.44) | −89.0° | 138.0 km/h |

The gas opens 0.0035 to 0.0052 s after race time 0, and the finish
crossing falls at the race time. So the race clock runs from the start
signal to the moment the body point crosses this plane, within one step.
An engine that loads the route file takes the plane from the transform;
one that does not can take it through the finish points above, normal
to the measured grid heading (yaw −82.27°, below), which lies within 0.5°
of the transform's facing. Confirmed on this track; on other
circuits the start gantry is probable.

**Lap time** (`dlc.rally.race_trace` `time_72`, the race statistics
record's race time, at `started` 1, `ended` 1, `end_reason` 1):

| Run | Race time | Trace |
| --- | --- | --- |
| A (`.local/runs/m3lap-a`) | 38.757 s | snapshot at frame 3700, after the start: race time only |
| **B (`.local/runs/m3lap-b`, the reference trace)** | **38.784 s** | whole lap |
| C (`.local/runs/m3lap-c`) | 38.798 s | whole lap |

B and C differ by 0.014 s (0.035 %); all three span 0.041 s (0.11 %),
which is well inside the 2 % gate. `physics-behaviour.py compare` passes B
against C, at 0-100 km/h 5.76 and 5.77 s. After the finish the AI keeps
lapping. Its flying laps, gantry to gantry, took 33.7 to 34.1 s; they
are not gated.

### Start state

| | |
| --- | --- |
| Grid | the pole, `start_location_00` of the route file. Measured: the body reference point settles at (−1790.46, 34.614, 1863.44) in the game frame, on the slot's x and z |
| Heading | measured: forward (−0.9901, −0.0413, 0.1344), yaw −82.27° (from +z towards +x), along the slot's facing |
| Start | standing, at rest, first gear, engine idling at 800 rpm. The car is dropped onto the grid when the race loads and settles about 18 s before the start |
| Throttle | the AI opens the gas within 0.005 s of the start signal. The clutch phase of scenario A follows, and the car first moves 0.52 s after the start |

### Settings

| | |
| --- | --- |
| Car, tune, tyres | car 445, stock, no upgrades, stock tyres; mass 1,560 kg |
| ABS | on: the setting word reads 1. It released a wheel on 62 and 66 steps of the lap |
| Traction and stability control | the settings were not read (their words are not known). Read over the lap from the cockpit lights' sources (finding "ABS, traction and stability flags"), the TCS intervention amount peaked at 0.064 and 0.042, under the light's 0.1, and the STM flag was 0 on every step. M3 leaves both out, as "Assists and input shaping" does. Which of the two the AI-driven car has on stays open |
| Gearbox | automatic: 1→2 at 3.49 s; second to fourth over the lap |
| Line | none shown; the AI follows its own racing line |
| Input | no pad. The AI writes the car's controls: gas and brake from 0 to 1, steer from −1 to 1, the same fields `fh1.physics_trace` reports. While it drives, the car runs in an AI-input mode that skips the player's brake curve, steering model and ABS timing, so these values are not pad values: see "What the AI's controls mean" |

### What the AI's controls mean

When the race flow hands the car to the AI, a mode flag in the car's
dynamics turns on, at the first step of the AI's gas, and stays on
through the lap. It is off before the start, in every pad run, and in a
no-AI control run on the same grid and event, so it belongs to the AI,
not to the race. In this mode the three controls skip the pad's shaping
and enter the physics further downstream. An engine that replays the
lap must feed them in at these stages:

| Control | Stage it enters under the AI | Rule | The pad's path, for comparison |
| --- | --- | --- | --- |
| `brake` | the wheels' brake value (a trace taken at the step's entry shows it one step behind the control; the step itself applies the value it reads, so an engine adds no delay) | each wheel's brake torque is brake × a per-wheel constant, linear, with no `BrakeInputScale`. The constant is 5.811 trace units on the fronts and 2.373 on the rears of the R34, the same to four digits over the lap's 7,500 AI steps: 1.57 to 1.60 × the pad's full-press torque (3.63 to 3.70) on both axles. In N·m (unit below) a front wheel takes about 6,970 × brake and a rear 2,850 × brake. The AI's brake changes at 16 per second at most, so `BrakeDelaySpeed` (20 per second) never binds | torque = `BrakeInputScale`(brake) × 4.48 to 4.56 front, 1.86 rear; a full press is 3.63 to 3.70 and 1.48 to 1.51 |
| ABS | the same brake model | retested every step against `ReleasePointABS` (0.71) on both axles, no steering blend, with a global release time of at most one step (see ABS) | release at the axle's `NoSteer`/`FullSteer` blend (−3.0 front, −2.5 rear straight), off for `DurationABS` |
| `steer` | the road wheels (the same one-step offset in the trace as the brake) | the mean angle of the two front wheels is 41.85° × steer (`SteerMaxAngle` is 42°), at every speed from 0 to 45 m/s, with no speed narrowing and no rate limit: over 7,329 AI steps the residual is under 0.01° on 99 % of steps, and the wheels follow jumps of the steer value within one step. The inner wheel turns about 4 % more than the outer (median ratio 1.042 above 3°) | the lock narrows with speed and the wheels move at a limited rate (see "Throttle, brake and steering from the pad") |
| `gas` | the engine's throttle | not ramped: it jumps between 1.0 and about 0.01 within one 11 to 13 ms step (up to 90 per second; 415 of 6,266 AI steps change faster than 5 per second), where `AccelDelaySpeed` (5 per second) would take 0.2 s. The engine's own load value lags it (boost and the closed-throttle term), so do not build a torque map from that value | ramped at about 5 per second |
| gears | — | the AI does not shift: the automatic box does, with the same thresholds as in pad runs ("Clutch and gearbox states") | the same |
| grip on dirt | a factor on both tyre forces of every wheel (the tyre's "AI grip" scale) | front 1 + 0.5 k and rear 1 + 0.55 k, so the rear's excess is 1.1 × the front's and the caps are 1.50 and 1.55 (confirmed). k is 0 unless at least one wheel stands on a surface with `OffRoadness` above 0 and the car moves faster than 0.5 m/s; a timer then runs from the step the first wheel reached such a surface and resets when none is on one. Below 10 m/s, k = 1. From 10 m/s, k = k_yaw × k_time: k_time is 1 for the first second, falls linearly to 0.5 at 3 s and stays 0.5; k_yaw is 0 below a yaw rate of 0.3 rad/s, 1 above 0.6 rad/s and linear between (the ramp's input is probable: it matches the car's yaw rate, median error 0.03 in k over the lap's 329 dirt steps, 81 % within 0.1, against 0.19 for the steer and 0.41 for a constant). That is why it falls with speed and rises with steer. The value written in a step applies from the next one (the 8 steps after leaving dirt; the lap file gives it per sample as `ai_grip`, already shifted, so a replay adds no delay). The AI controller adds further terms to the same factor (a cornering term, a heavy-braking term, a term on entering some controller states; [RACE_AI](RACE_AI.md#difficulty-and-rubber-banding)); all were 0 on this lap. The total is clamped to 0 to 2 | 1: every writer found is AI controller code, so a pad-driven car keeps 1 (probable) |

So the lap's `steer` is a fraction of `SteerMaxAngle` at the road
wheels, `brake` a fraction of the AI's linear brake torque, and `gas` the
engine throttle. Measured on one car. The flag's only reader found is
the ABS branch; whether the same flag or the AI's own write path
switches the brake and steering maps is not decoded, and neither is the
flag's writer.

**Brake torque unit.** One unit of the wheels' brake torque value is
about 1,200 N·m on both axles. A wheel balance on the AI's clutch-open,
braked steps (the gear change of each braking downshift: the tyre's F_x
× the rolling radius minus `List_TireCompound.MomentInertia`
(1.6 kg·m²) × the wheel's angular acceleration) gives 1,190 to
1,230 N·m per unit on three wheels (medians; quartiles within 3 %), the
front left noisier at 1,060. A held pad brake of 0.37 with no ABS
release (route `fh1-physics-steer-speed`, 0.47 s) settles it: at
1,200 N·m per unit the brakes, wheel inertia and engine rebuild the
tyres' F_x to −11.02 against −11.09 m/s², where the basis of the
3,900 and 1,750 N·m under Brakes (1,066 and 1,175 N·m per unit) gives
−10.08, 9 % short. That basis came from full-press stops, where the ABS
cycles the wheels through lock and the balance reads low on the fronts;
on those stops 1,200 over-predicts the tyre force by 10 %, so a
full-press stop is no calibration (the tyre, not the brake, sets it).
Use 1,200 N·m per unit for partial braking, the AI's included.

**Check: the first braking zone** (10.8 to 11.3 s, 39.4 to 32.0 m/s,
brake 0.40 to 0.45, third gear, clutch locked). The oracle decelerates
at 15.0 m/s² along the body, with gravity along the road +0.87 m/s², so
the tyres make −15.1 m/s² of force over mass. Rebuilt from the trace's
brake values through the AI map at 1,200 N·m per unit, with the lap's
ABS releases: brakes −15.3, wheel inertia +0.6, engine braking and
engine inertia in third −0.4 (the closed-throttle torque of "Engine
inertia and free rev"), so tyre force −15.1; with the grade and drag
(−0.3), −14.6 m/s², 3 % under the oracle. Over the whole stop (10.75 to
12.05 s, to the 3→2 change) the rebuilt tyre force is −11.3 against
−11.5 m/s², and the deceleration −10.8 against −11.5 m/s² (6 % under).
The old linear pedal (3,900 and 1,750 N·m × brake) gives −9.8 m/s² from
the brakes alone, and the AI map without its ABS releases about −17, so
the engine needs both the map and the AI's ABS rule. With the pad-basis
unit (1,066 and 1,175 N·m) the zone rebuilds to −13.3 m/s², 12 % short.

**Check: the first slow corner** (12.0 to 13.0 s, 23.6 to 24.9 m/s,
steer −0.06 to −0.20). The road wheels read 2.6° to 9.5°, which is
41.85° × the previous step's steer within 0.01°; the lateral
acceleration is 11 to 13 m/s² with single samples to 22 (path radius about 47 m). Under the pad's
speed-narrowed lock the same steer values would give under 1°.

**Check: the first corner** (300 to 400 m, 12.1 to 16.0 s, 24.2 to
30.4 m/s, second gear, mostly at part or full throttle). The car turns
left. From 12.99 to 14.6 s the AI cuts the inside over dirt: the front
left wheel is on surface 1 for 43 % of the window and the rear left for
41 %. From 12.31 to 12.59 s the inner wheels leave the ground (the front
left on 19 steps, the rear left on 11), so the steady part of the corner
is 14.7 to 16.0 s: 88 steps, all four wheels down on asphalt, a_lat
−11 to −15 m/s². The tyre's per-wheel state there (medians, N; α from
the contact velocities above), and over the whole window:

| Wheel | 14.7 to 16.0 s: load | α | s_y | μ_y | \|F_y\| | F_y / load | Whole window: load | α | \|F_y\| |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| front left (inner) | 2,694 | 2.95° | 0.31 | 0.73 | 3,110 | 1.18 | 2,688 | 2.76° | 2,973 |
| front right (outer) | 6,550 | 2.85° | 0.34 | 0.67 | 7,834 | 1.18 | 6,432 | 2.71° | 8,260 |
| rear right (outer) | 5,638 | 2.24° | 0.26 | 0.60 | 5,846 | 1.03 | 5,358 | 2.15° | 6,313 |
| rear left (inner) | 2,618 | 2.30° | 0.24 | 0.69 | 2,539 | 0.97 | 2,537 | 2.19° | 2,412 |

The tyre law above, fed the oracle's slip angles, slip ratios, loads,
surfaces and AI grip factor, gives each wheel's traced F_y with a median
ratio of 1.002 to 1.004 (5th to 95th percentile 1.001 to 1.02) over the
whole window. The four lateral forces sum to 12.5 m/s² of the car's mass
(traced 12.47, rebuilt 12.50, median). Projected on the body's lateral
axis with the fronts' steer, the tyre forces give −12.5 m/s² over the
window, where the lap's `a_lat` reads −11 to −15. No tyre is near its
peak: s_y is 0.2 to 0.5. The peak F_y / load falls with load, through
the curves' `FrictionScale` pair: on a front wheel about 1.74 at 1.7 kN,
1.64 at 4.3 kN, 1.57 at 6.2 kN and 1.50 at 8 kN.

Two terms carry the corner. **The compound's `TorqueFreeLatFrictionScale`
(1.8)**: without it the same slips give 6.9 m/s², which is the 5 to
8 m/s² an engine without it reaches, with its front axle saturating at
8 to 15° of lock. **The AI's grip factor on dirt** (see "What the AI's
controls mean"): without it the window gives 11.1 m/s² (about 11 % less
from 322 to 365 m, where a wheel is on dirt).

**Load transfer in the corner.** Each wheel's load is its spring force
(rate × compression) plus its damper force plus the anti-roll bar's
(confirmed: the remainder after spring and bar has a median of −0.5 to
+0.3 hundred N on each wheel over 14.7 to 16.0 s, the damper's swing).
Over 14.7 to 16.0 s each front wheel's load moves by 1,920 N from the
inner to the outer wheel and each rear wheel's by 1,610 N, so the front
axle takes 55.5 % of the lateral load transfer (quartiles 54 to 56 %).
The roll stiffness from the springs and bars predicts 58 %: per axle the
springs give k_s × t² / 2 and the bar k_bar × t², with k_s = 855 and 645
(100 N/m), k_bar = 144.1 and 96.05 (100 N/m), and tracks t = 1.541 and
1.530 m, which is 1,358 front against 980 rear (100 N·m/rad). The bars
carry 25 % of the front's transfer and 22 % of the rear's (traced; 25 and
23 % predicted). The front's share is about its 57.5 % share of the
weight, so the split does not overload the front. **Arm:** the size of
the transfer matches the lateral tyre forces acting 0.28 m below the
centre of mass (0.278 m, quartiles 0.273 to 0.283), the same as the
0.27 m pitch arm of scenario B. For M3, apply the tyres' lateral forces
through the same 0.27 to 0.28 m arm as the longitudinal ones, not at the
contact patch (0.47 m below the centre of mass). At the contact patch an
engine moves 1.7 times too much load onto the outer wheels, which
saturates the outer front first.

**Check: speed in a full-throttle corner** (Q40, 2026-11-21). From
`lap.jsonl`, samples at gas ≥ 0.97 for ±0.1 s, no brake, the clutch
engaged, one gear, all four wheels down on asphalt, binned by gear, speed
and the window's mean |a_lat|. The acceleration is the one along the
path (velocity · acceleration / speed), with gravity along the path
removed. Do not use `a_long` for this: it is along the body's forward
axis, which in a corner points about 1.5 to 2° inside the velocity, so it
reads a_lat × β higher (2.37 against 1.97 m/s² in the first row). The
slip angles are kinematic, from the body point's velocity, the yaw rate
and the axle arms (1.133 m front, 1.532 m rear: the 57.5 % front weight on
the 2.665 m wheelbase) with the road wheels at 41.85° × the previous
sample's steer. In the first corner (14.7 to 16.0 s) that gives 2.95°
front and 2.30° rear, against the traced 2.85 to 2.95° and 2.24 to
2.30°.

| Gear, speed | \|a_lat\| | Along the path | Straight, same bin | Cornering cost | a_lat · Σ w sin α | α front | α rear | Samples |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 3rd, 130 to 140 km/h | 12 to 14 | 1.97 | 2.42 | 0.46 | 0.68 | 3.4° | 2.6° | 31 |
| 3rd, 130 to 140 km/h | 14 to 16 | 1.79 | 2.42 | 0.63 | 0.80 | 3.6° | 2.2° | 29 |
| 3rd, 140 to 150 km/h | 10 to 12 | 1.78 | 2.27 | 0.49 | 0.54 | 3.5° | 2.5° | 21 |
| 3rd, 140 to 150 km/h | 12 to 14 | 1.83 | 2.27 | 0.44 | 0.62 | 3.2° | 2.5° | 22 |
| 2nd, 80 to 90 km/h | 10 to 12 | 3.42 | 3.92 | 0.50 | 0.53 | 3.2° | 2.5° | 45 |
| 2nd, 100 to 110 km/h | 10 to 12 | 2.84 | 3.25 | 0.41 | 0.45 | 2.5° | 2.2° | 28 |
| 2nd, 100 to 110 km/h | 12 to 14 | 2.85 | 3.25 | 0.40 | 0.58 | 2.8° | 2.4° | 14 |

All accelerations in m/s². The corner and straight samples of a bin run
at the same rpm within 2 %, so the engine's torque is the same. So at full
throttle the oracle loses only 0.4 to 0.6 m/s² to a 12 to 15 m/s² corner,
0.7 to 1.0 of the drag that F_y across the wheel's heading predicts (the
kinematic angles carry the Ackermann and sample noise, so the prediction
is high rather than low). The corner samples come from four stretches of
one run (15.1 to 15.6, 21.4 to 23.2, 26.4 to 27.4 and 33.0 to 34.6 s).
Samples within 0.1 s of the throttle reaching 1 are not used.

**The 600 to 650 m stretch** is not all asphalt for the oracle: its left
wheels are on dirt from about 622 to 647 m (the AI's grip factor reads
1.21 front and 1.23 rear there), and the road climbs.

| Distance | t | Speed | d(speed)/dt | Along the path, gravity removed | Grade | \|a_lat\| | α front | α rear |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 600 to 622 m, asphalt | 21.70 to 22.27 s | 131.7 → 135.3 km/h | 1.78 | 1.94 | −0.17 | 13.7 | 3.1° | 2.2° |
| 622 to 647 m, left wheels on dirt | 22.28 to 22.93 s | 135.4 → 138.0 km/h | 1.10 | 1.93 | −0.94 | 13.0 | 2.2° | 1.3° |
| 647 to 662 m, asphalt | 22.95 to 23.32 s | 138.0 → 138.5 km/h | 0.37 | 1.43 | −1.07 | 14.2 | 5.1° | 3.6° |

The oracle's front tyres there run at about 3° of slip, a normalised
angle s_y of about 0.3 (the first corner's 0.31 to 0.34 at 2.9°). At
s_y 0.5 to 0.8 a front tyre runs about 4.5 to 7°, which costs about 0.3 to
0.8 m/s² more at 13 m/s² by the rule above. That is under half of a 2.5
to 3 m/s² gap between a car that loses speed and the oracle on the same
stretch, so cornering drag alone does not explain such a gap; the rest is
open.

### Files and format

The engine reads `.local/re/physics/oracle-lap/` on multivac (copy it
beside the engine's oracle data):

- **`lap.jsonl`**: one line per 1/60 s of simulated time, from 2 s before
  the start to 1 s after the finish (frames −120 to 2,387), then the
  run's final `dlc.rally.race_trace` event. Each sample is an
  `fh1.physics_trace` event that `physics-behaviour.py` reads as it stands
  (`summary lap.jsonl --clock-hz 60`), with `mode` 3 and `frame` =
  round(t × 60). It adds these keys:

| Key | Meaning |
| --- | --- |
| `t_s` | simulated time from the start signal, s |
| `cars` | `0:R34:0:speed:rpm:gear:gas:brake:steer`, the nine fields of the trace format (speed in m/s; gear −1 reverse, 0 neutral) |
| `x`, `y`, `z` | the body reference point in the game frame of [FORMAT-COLLISION](../formats/COLLISION.md#coordinate-frame-and-units), m |
| `yaw_deg` | heading, the angle of the body's forward axis from +z towards +x |
| `forward`, `up` | the body's z and y rows (unit vectors) |
| `vx`, `vy`, `vz` | velocity, m/s, world |
| `a_long`, `a_lat` | acceleration along the forward axis and along the body's x row, m/s², from the velocity 1/120 s either side. `a_lat` is negative while `yaw_deg` falls |
| `clutch`, `handbrake` | the other two control words |
| `distance_m` | path length of the body point from t = 0 |
| `surfaces`, `contact` | each wheel's surface index and contact flag (front left, front right, rear right, rear left, probable) |
| `ai_grip` | the AI's grip factor on dirt, front axle and rear axle, interpolated like the positions (1 off dirt) |

- **`lap.json`**: race, gate, start state, settings (the tables above) and,
  per run, the checks: race and lap time, launch delay, gate crossings,
  ABS steps, peak accelerations, surface shares, step dt range and how
  many control words were repaired.

**Control words.** The controls read at a step's entry are cleared
between steps now and then (finding "controls at step entry are not the
step's input"). A lone exact zero between two non-zero neighbours is
replaced by their mean: 713 and 748 words in runs B and C. No step is
left with gas and brake both 0 for one or two steps between full-throttle
neighbours. Positions and speeds need no repair. Take gas and brake against `distance_m` for the
replay.

**Clean lap.** No car contact (the field is empty). Wall contact is
inferred, not read: no sample shows a speed loss beyond braking, and the
collision pulses are not in the trace. The peaks are 1.73 g longitudinal under
braking at 40 m/s (brake 0.45) and 1.3 to 1.8 g lateral in
the two slow corners, with single 60 Hz samples up to 3.0 g over the dirt
edges. Those peaks match the yaw rate times the speed (17.3 m/s² against
17.5 at 31 s), so they are cornering. The 1.7 to 1.8 g figures fit the
tyre's peak F/load of about 1.8 under "Scenario B".

### What the engine must reproduce

- **Gate:** the race time from its own start signal to its body point
  crossing the plane above, within 2 % of 38.78 s (38.01 to 39.56 s).
  Report the run in `physics-behaviour.py compare` against `lap.jsonl`.
- The engine needs friction for asphalt and dirt (surfaces 0 and 1): the
  AI's line cuts two corners onto dirt. The tyre's lateral use of the
  surface columns is under "Off-road surfaces" (confirmed on this lap);
  the engine also needs the AI's grip factor on dirt (`ai_grip`). The 2 %
  gate depends on both.
- For `compare` to see a race time, the engine's own file needs `mode` 3
  samples and a final `dlc.rally.race_trace` event with `started`,
  `ended` and `end_reason` the strings "1" and `time_72` its race time.
- The route's frame numbers (snapshot 1800, start near 2750) are output
  frames, which depend on the machine; re-check them on another host.
- The engine's start is the same standing start: idle, first gear, gas at
  t = 0. Its own clutch phase sets the first 0.5 s.

## Unknowns

| Part | State | What closes it |
| --- | --- | --- |
| `MaxForwardSpeedMphToAutoEnterReverse` default override | gate logic confirmed; exact DB/INI runtime value if overridden per car (`probable` near-stop low mph) | check `PhysicsSettings.ini` / `gamedb.slt` value at run start (default low near-stop threshold) |
| `VelDepFriction` secondary sub-ramp attributes | 16-float block, `|v_x|`/`|v_y|` channels, `load_scale`, `MaxVelDepCoeffVel * dt` slew, and `-sign(v) * coeff * N` confirmed; exact 1-to-1 XML attribute order for the secondary torque/slip sub-ramps `probable` | cross-check the remaining 10 secondary floats against `surfaceTypes.xml` attributes |
| TCS state-1 guard vs continuous torque cut | torque cut `(1 - tcs_amount)` and wheel-`omega` trim both confirmed; `gearbox_state == 1` guard on the wheel-`omega` trim (`probable` launch-only wheel-clamp while continuous torque cut applies across gears) | launch + 1→2 upshift trace with TCS active |
| Brake constant 80/200 mph weighting & decel-table exact algebra | **confirmed/resolved:** `brake_const` (`4 * bias_opt * bias_eff * g_max * pressure_mult` front, `4 * (1 - bias_opt) * (1 - bias_eff) * g_max * pressure_mult` rear), 3-point `pressure_mult` `(0 -> 0, 0.5 -> 1.8181818, 1.0 -> 4.3478260)`, 10-point normalized `decel_table` Catmull-Rom speed scaling, and `-(m_kg * (g / 4) * R) * T_brake_trace * clamp(omega / pi, -1, 1)` (with no `surface_grip` multiplier) confirmed | none (closed) |
| Downforce `pitch_aoa_factor` & `DFTorqueScaleOneSliderInput0` | 3D aero drag/downforce and `List_AeroPhysics` lerp confirmed; exact trigonometric pitch-ramp form around `AngleZeroDownforce` `probable` | check pitch-ramp curve on a high-downforce car over crests |
| `RobScale` and the unused timed overboost | **confirmed/resolved:** the timed overboost (`RobMinRPM`..`RobMaxDuration`) is always zero at car load and never populated by `gamedb.slt` or `PhysicsSettings.ini` (`f_rob` = 1); `List_UpgradeEngine*.RobScale` (`0.9224` on R34) is instead folded directly into `S_upg`, matching `Data_Car.SimPeakTorque * 100` across `176/176` stock cars (`< 0.05 N·m`); earlier `0.71x` empirical fit origin also resolved (`+396` normalizes by `T_wot_peak = 397.6010 N·m`, `GameTorqueScale` applies only to `T_drive`, and `J = engine + flywheel`) | none (closed) |
| Launch `rpm_low`/`rpm_top` `StartRPM` vs `redline` branch | falling `tau` envelope (`0.20 -> 0.01`, `5,485 -> 2,017` rpm on R34) confirmed against Scenario A trace; exact condition selecting `StartRPM` envelope vs boosted `clamp(redline * 0.95, idle, max_angvel)` / NA `lerp(redline, max_angvel, 0.30)` `probable` | verify launch controller upper/lower branch across NA and boosted cars; default: use the Scenario A-verified `StartRPM` falling `tau` envelope |
| LSD deceleration-side negative `T_def_in` | **confirmed/resolved:** all `493/493` `List_UpgradeDrivetrainDifferential` rows in `gamedb.slt` have `LimitedSlipAccelDefInputTorque = 50.0 N·m` (`0` negative rows), and both AWD and 2WD solvers evaluate signed `T_drive` (without `fabs`, unsplit across `Front`/`Rear`/`Center`) over `[min(0, T_def_in), max(0, T_def_in)]`, selecting `T_decel` whenever `T_drive <= 0` (including forward engine braking and Reverse when `T_clutch > 0`) | none (closed) |
| `ControllerAdvancedOptions` pad deadzone pre-curve | pad speed-sensitive filter and `FrictionTorqueMod` confirmed; exact upstream deadzone / linearity pre-shaping curve `open` | decode upstream input manager deadzone rescaling; interim: rescale inside/outside deadzones linearly to `[0, 1]` |
| Auto-Brake proportional gain polynomial | `AutoBrakeOn` gate and racing-line lookahead speed query pipeline confirmed; exact threshold margin and gain polynomial `probable` | trace the auto-brake's gain constants across corners; interim: proportional brake demand on excess speed |
| 3D Driving Line ribbon width & draw-distance cutoffs | mode enum, curvature/braking `1/75 s` integration, `± 5.0 m/s` band, and exact RGB transitions confirmed; exact ribbon half-width in meters and draw-distance node-window bounds `probable` | read ribbon half-width and window bounds; interim: track-width-clamped fixed ribbon width |
| Temperature, pressure, wear, camber | stay within 1 % of 1 on R34 drives | not needed for M3 |
| Aligning torque | outputs seen, not used here | steering feel, after M3 |
| Collision shape | out of scope here | [FORMAT-COLLISION](../formats/COLLISION.md) |

## Tolerances

- The oracle repeats its sim-time crossings within 0.4 % (four runs; 0-100 within 0.24 % in two) and
  its braking deceleration within 0.2 % (two runs). The physics-behaviour
  summary on the frame clock repeats only within about 2.5 %.
- The M3 gate is 2 % on 0-100 km/h (sim time) and on scenario B's mean
  deceleration; the intermediate crossings take 2 % or 0.05 s, the larger,
  because the clutch phase dominates the first second.
- Quantities marked measured fit (drag) carry their own
  spread; a miss within those spreads is not an implementation bug.
- Bit-exact agreement is not a goal; the step only has to keep the
  oracle's rate of about 360 Hz (an engine may use 1/120 s with three
  substeps).

## Tests

Oracle side (multivac, run lock, hidden, a copy of the pinned seed):

- `tools/run-fh1-render-test.py config/render-tests/fh1-physics-launch-brake.fh1test --state-root .local/render-seeds/acc9-stock --hidden`
  with `--game-argument=` for each of `--pinyon_shift_physics_trace=6`,
  `--pinyon_shift_physics_oracle=true`,
  `--pinyon_shift_physics_oracle_snapshot_frame=1095` and
  `--pinyon_shift_physics_oracle_trace_ticks=800`. It writes the JSONL
  events and `physics-oracle.bin` (scenarios A and B).
- The same with `config/render-tests/fh1-physics-accel.fh1test` (scenario A's
  0-100; Run C), and with `config/render-tests/fh1-physics-steer.fh1test`, trace
  N = 1 and 600 trace ticks (the turn circle), and with
  `config/render-tests/fh1-physics-steer-speed.fh1test` and the
  launch-brake arguments (the pad's steering and partial brake at speed).
- The oracle lap: `tools/create-oracle-lap-seed.py` (above), then
  `config/render-tests/fh1-oracle-lap.fh1test` on that seed with the trace
  and oracle arguments of "Oracle lap for the M3 gate", twice, and
  `tools/re/oracle-lap.py <run B> --repeat <run C> --meta <json> --output
  .local/re/physics/oracle-lap`. The two race times agree within 0.1 %.
- `tools/physics-behaviour.py summary <result.json>` for the frame-clock
  summary; `tools/re/physics-inject-compare.py` reads the body trace.

Engine side, as unit tests on the R34's rows and Slice 1 systems:

- The inertia from the box rule and the spring, damper and clamp rates
  from the per-mass rule against the values above.
- The substep count n = ⌈dt × 359⌉ for dt 1/120, 1/60 and the clamp.
- The tyre curve read at a load between the two curves, the sidewall
  factor, off-road dirt peak-slip invariance (`sigma_peak` unchanged, `alpha_peak` stretched to 18°), and `VelDepFriction` slew-clamped `-sign(v) * coeff * N` damping.
- Scenarios A and B and the turn circle on the analytic ground, against
  the tolerances — specifically verifying the **4-point Scenario B parity fixes** (simultaneous `|v_fwd| < MaxForwardSpeedMphToAutoEnterReverse * 0.44704` reverse gate, `target_rpm` launch PID normalization, direct `BrakeInputScale` `0.81` without `/ 0.81`, and signed-`T_drive` 3-diff LSDs with 4×4 inertia solve) reproduce the `8.57 m/s²` (`± 2%`) mean deceleration.
- Per-car brake constant initialization (`BrakeTorqueSlider`, `BrakeBiasSlider` shifted by `0.015`, no thermal fade, `Front/RearBrakeSize` ignored), direct inertia `J = 0.20350672` kg·m² with closed-throttle decel `132.816 / 0.20350672 = 652.64 rad/s²` (`T_closed` and `T_extra` unscaled by `S_upg`), `StallRPM` idle clamp at `throttle = 0` (`omega_eng >= StallRPM * pi / 30`, clutch open), negative `+396` load (`-0.3802` across the `6,800..8,000 rpm` closed-throttle plateau on R34), `176/176` `Data_Car.SimPeakTorque * 100` (`<= 0.0013 N·m`, `397.6010 N·m` on R34) and `176/176` `SimPeakPower * 100` (`<= 0.75 W`) match via the sequential `P_prev` static sweep, `GameTorqueScale` applied only to wheel `T_drive` (not `T_engine` or open-clutch `d(omega_eng)/dt`), `100 W` turbo spool ODE (`tau_turb = 0.01 * MomentInertia = 0.19 s`, `[7,457 W, 745,700 W]`, `BoostMinPSI = 3.675 psi`, PSI-filtered BOV hysteresis, `S_upg` including `List_UpgradeEngine*.RobScale`, no timed overboost) vs `15 Hz` boost-lagged supercharger (`range = RedlineRPM`, `BoostMinPSI_sc = 3.675 psi`, excess-only `TorqueDropOff`), `BodyAeroLongitudinalDrag * 9.80665 / 67.056² = 0.403783 N/(m/s)²` (`185.141` on R34) in Scenario A 1st gear (`1.6..3.0 s`) + `HighSpeedDrag` (`119.3..122.9 m/s`) + aerodynamic drafting (`40..150 mph`), signed-`T_drive` 3-diff LSD torque split, TCS/STM/ABS/No-ABS (`brake >= 0.975`, `1.05x` friction scale), Manual+Clutch damage/rate penalties, `FrictionTorqueMod` (`Assisted`/`Normal`/`Simulation`), and 3D Driving Line `± 5.0 m/s` RGB transitions.
- The oracle lap on the world's collision: the race time from the start
  signal to the gate within 2 % of 38.78 s, following `lap.jsonl`.
