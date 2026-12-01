# 模拟器车辆状态字段补齐分析（climate / charge / drive / closures / location）

> 对照文档：`tesla-miniapp/tesla-vehicle-data-fields.md`
> 对照实现：`simulator/tesla_protocol/dispatcher.py`
> 协议定义：`simulator/tesla_protocol/protobuf/vehicle.proto`、`common.proto`

## 1. 结论概览

文档中这五类状态共列出 **126** 个字段，模拟器当前已填充 **36** 个，缺少 **90** 个（本轮已全部补齐）。

| 状态 | 文档字段数 | 原已实现 | 缺失 | 本次处理 |
| --- | ---: | ---: | ---: | --- |
| DriveState | 14 | 5 | 9 | 全部补齐（导航字段按 `route_active` 条件出现） |
| LocationState | 20 | 4 | 16 | 全部补齐 |
| ChargeState | 50 | 12 | 38 | 全部补齐 |
| ClimateState | 29 | 8 | 21 | 全部补齐 |
| ClosuresState | 13 | 7 | 6 | 全部补齐 |
| **合计** | **126** | **36** | **90** | **90 个全部覆盖** |

说明：

- 文档未列、但 proto 中已有的 `timestamp`、`is_auto_conditioning_on` 等字段当前已经实现，不计入上表。
- 本次处理文档列出的五类状态；`tire_pressure_state` 以及 `closures_state` 中文档未列的哨兵/代客/前备箱电动盖板等扩展字段不在本次范围。
- 文档中 `steering_wheel_heater` 写的是 **124**，proto 实际是 **125**。实现以 proto 为准，避免写错字段号。

---

## 2. DriveState 缺失字段（9 个）

已实现：`shift_state`、`speed`、`power`、`speed_float`、`timestamp`。

| 字段 | 编号 | 类型 | 当前 | 补充方案 |
| --- | ---: | --- | --- | --- |
| odometer_in_hundredths_of_a_mile | 105 | int32 | 未填充 | 新增 `odometer_miles` 数据项，乘 100 后写入 |
| active_route_destination | 7 | string | 未填充 | `route_active=True` 时写入导航目的地 |
| active_route_minutes_to_arrival | 8 | float | 未填充 | 同上 |
| active_route_miles_to_arrival | 9 | float | 未填充 | 同上 |
| active_route_traffic_minutes_delay | 10 | float | 未填充 | 同上 |
| active_route_energy_at_arrival | 11 | float | 未填充 | 同上 |
| active_route_coordinates | 12 | LatLong | 未填充 | 同上，写入模拟经纬度 |
| last_route_update | 14 | uint32 | 未填充 | 每次填充 DriveState 时写入当前 Unix 时间 |
| last_traffic_update | 15 | Timestamp | 未填充 | 每次填充 DriveState 时写入当前时间 |

导航相关字段只在有导航时出现，符合真车行为；默认手动模式不伪造导航目的地。

---

## 3. ChargeState 缺失字段（38 个）

已实现：`charging_state`、`charge_limit_soc`、`charge_limit_soc_std`、`charge_limit_soc_min`、`charge_limit_soc_max`、`battery_range`、`est_battery_range`、`ideal_battery_range`、`battery_level`、`usable_battery_level`、`charger_power`、`charge_port_door_open`。

| 字段 | 编号 | 类型 | 当前 | 补充方案 |
| --- | ---: | --- | --- | --- |
| fast_charger_type | 2 | ChargerType | 未填充 | 默认 `SNA`；快充时按数据项 |
| fast_charger_brand | 3 | ChargerBrand | 未填充 | 默认 `SNA` |
| max_range_charge_counter | 109 | int32 | 未填充 | 数据项，默认 0 |
| fast_charger_present | 110 | bool | 未填充 | 数据项，默认 `false` |
| charge_energy_added | 116 | float | 未填充 | 数据项，默认 0.0；剧本充电阶段递增 |
| charge_miles_added_rated | 117 | float | 未填充 | 数据项，默认 0.0 |
| charge_miles_added_ideal | 118 | float | 未填充 | 数据项，默认 0.0 |
| charger_voltage | 119 | int32 | 未填充 | 充电时 220V，否则 0 |
| charger_pilot_current | 120 | int32 | 未填充 | 充电时 32A，否则 0 |
| charger_actual_current | 121 | int32 | 未填充 | 由 `charge_power_kw × 1000 / 220` 推导 |
| minutes_to_full_charge | 123 | int32 | 未填充 | 按 60kWh 电池与当前功率估算 |
| minutes_to_charge_limit | 142 | int32 | 未填充 | 按当前 SOC 到 `charge_limit_soc` 估算 |
| trip_charging | 125 | bool | 未填充 | 数据项，默认 `false` |
| charge_rate_mph | 126 | int32 | 未填充 | 由功率 × 3.5 估算，未充电为 0 |
| conn_charge_cable | 28 | CableType | 未填充 | 充电时 `GB_AC`，否则 `SNA` |
| scheduled_charging_start_time | 129 | uint64 | 未填充 | 数据项，默认 0 |
| scheduled_charging_pending | 130 | bool | 未填充 | 数据项，默认 `false` |
| scheduled_departure_time | 31 | Timestamp | 未填充 | 数据项为 Unix 秒，默认 0 |
| user_charge_enable_request | 132 | bool | 未填充 | 充电中为 `true`，否则 `false` |
| charge_enable_request | 133 | bool | 未填充 | 充电中为 `true`，否则 `false` |
| charger_phases | 134 | int32 | 未填充 | 充电时 1 相，否则 0 |
| charge_port_latch | 35 | ChargePortLatchState | 未填充 | 充电时 `Engaged`，否则 `Disengaged` |
| charge_port_cold_weather_mode | 136 | bool | 未填充 | 数据项，默认 `false` |
| charge_current_request | 137 | int32 | 未填充 | 充电时等于实际电流 |
| charge_current_request_max | 138 | int32 | 未填充 | 数据项，默认 32A |
| managed_charging_active | 139 | bool | 未填充 | 数据项，默认 `false` |
| managed_charging_user_canceled | 140 | bool | 未填充 | 数据项，默认 `false` |
| managed_charging_start_time | 141 | uint64 | 未填充 | 数据项，默认 0 |
| charging_amps | 149 | int32 | 未填充 | 充电时等于实际电流 |
| scheduled_charging_mode | 148 | ScheduledChargingMode | 未填充 | 数据项，默认 `Off` |
| scheduled_charging_start_time_minutes | 150 | uint32 | 未填充 | 数据项，默认 0 |
| scheduled_departure_time_minutes | 151 | uint32 | 未填充 | 数据项，默认 0 |
| preconditioning_enabled | 152 | bool | 未填充 | 数据项，默认 `false` |
| charge_port_color | 155 | ChargePortColor_E | 未填充 | 充电时 `Green`，否则 `Off` |
| charge_rate_mph_float | 156 | float | 未填充 | 与 `charge_rate_mph` 同源的浮点值 |
| charge_limit_reason | 157 | ChargeLimitReason | 未填充 | 默认 `None`（1） |
| managed_charging_state | 158 | ManagedChargingState | 未填充 | 未启用时填 `not_allowed` |
| charge_cable_unlatched | 159 | bool | 未填充 | 数据项，默认 `false` |

另外，收到 `chargingSetLimitAction` 时同步更新 `charge_limit_soc`，避免充电上限一直固定为 80%。

---

## 4. ClimateState 缺失字段（21 个）

已实现：`inside_temp_celsius`、`outside_temp_celsius`、`driver_temp_setting`、`passenger_temp_setting`、`fan_status`、`is_climate_on`、`min_avail_temp_celsius`、`max_avail_temp_celsius`。

| 字段 | 编号 | 类型 | 当前 | 补充方案 |
| --- | ---: | --- | --- | --- |
| left_temp_direction | 105 | int32 | 未填充 | 数据项，默认 0 |
| right_temp_direction | 106 | int32 | 未填充 | 数据项，默认 0 |
| is_front_defroster_on | 107 | bool | 未填充 | 数据项，默认 `false` |
| is_rear_defroster_on | 108 | bool | 未填充 | 数据项，默认 `false` |
| seat_heater_left | 113 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_right | 114 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_rear_left | 115 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_rear_right | 116 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_rear_center | 117 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_rear_right_back | 118 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_rear_left_back | 119 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_third_row_right | 120 | int32 | 未填充 | 数据项，0=关 |
| seat_heater_third_row_left | 121 | int32 | 未填充 | 数据项，0=关 |
| battery_heater | 122 | bool | 未填充 | 数据项，默认 `false` |
| battery_heater_no_power | 123 | bool | 未填充 | 数据项，默认 `false` |
| steering_wheel_heater | 124（proto 125） | bool | 未填充 | 数据项，默认 `false` |
| wiper_blade_heater | 126 | bool | 未填充 | 数据项，默认 `false` |
| side_mirror_heaters | 127 | bool | 未填充 | 数据项，默认 `false` |
| is_preconditioning | 128 | bool | 未填充 | 数据项，默认 `false` |
| remote_heater_control_enabled | 129 | bool | 未填充 | 数据项，默认 `true` |
| climate_keeper_mode | 30 | ClimateKeeperMode | 未填充 | 数据项，默认 `Off` |

座椅加热档位按 proto 的 `SeatHeaterLevel_E`：0=Off、1=Low、2=Med、3=High。

---

## 5. ClosuresState 缺失字段（6 个）

已实现：`door_open_driver_front`、`door_open_driver_rear`、`door_open_passenger_front`、`door_open_passenger_rear`、`door_open_trunk_front`、`door_open_trunk_rear`、`locked`。

| 字段 | 编号 | 类型 | 当前 | 补充方案 |
| --- | ---: | --- | --- | --- |
| window_open_driver_front | 107 | bool | 未填充 | 数据项，默认 `false` |
| window_open_passenger_front | 108 | bool | 未填充 | 数据项，默认 `false` |
| window_open_driver_rear | 109 | bool | 未填充 | 数据项，默认 `false` |
| window_open_passenger_rear | 110 | bool | 未填充 | 数据项，默认 `false` |
| sun_roof_state | 11 | SunRoofState | 未填充 | 数据项，默认 `Closed` |
| sun_roof_percent_open | 112 | int32 | 未填充 | 数据项，默认 0 |

---

## 6. LocationState 缺失字段（16 个）

已实现：`latitude`、`longitude`、`heading`、`timestamp`。

| 字段 | 编号 | 类型 | 当前 | 补充方案 |
| --- | ---: | --- | --- | --- |
| gps_as_of | 104 | uint64 | 未填充 | 默认使用当前 Unix 时间 |
| native_location_supported | 105 | bool | 未填充 | 数据项，默认 `true` |
| native_latitude | 106 | float | 未填充 | 数据项，默认与 `latitude` 相同 |
| native_longitude | 107 | float | 未填充 | 数据项，默认与 `longitude` 相同 |
| native_type | 8 | GPSCoordinateType | 未填充 | 数据项，默认 `GCJ`（中国） |
| corrected_latitude | 109 | float | 未填充 | 数据项，默认与 `latitude` 相同 |
| corrected_longitude | 110 | float | 未填充 | 数据项，默认与 `longitude` 相同 |
| homelink_nearby | 112 | bool | 未填充 | 数据项，默认 `false` |
| location_name | 113 | string | 未填充 | 数据项，默认 `上海市黄浦区` |
| geo_latitude | 114 | float | 未填充 | 数据项，默认与 `latitude` 相同 |
| geo_longitude | 115 | float | 未填充 | 数据项，默认与 `longitude` 相同 |
| geo_heading | 116 | float | 未填充 | 数据项，默认与 `heading` 相同 |
| geo_elevation | 117 | float | 未填充 | 数据项，默认 4.0 米 |
| geo_accuracy | 118 | float | 未填充 | 数据项，默认 5.0 米 |
| estimated_gps_valid | 119 | bool | 未填充 | 数据项，默认 `true` |
| estimated_to_raw_distance | 120 | float | 未填充 | 数据项，默认 0.0 米 |

默认坐标为上海（`31.2304, 121.4737`），`native_type` 使用 `GCJ`；所有字段均可通过 `TelemetryState.data` 覆盖。

---

## 7. 文档与 proto 的差异记录

| 位置 | 文档 | proto 实际 | 处理 |
| --- | --- | --- | --- |
| ClimateState.steering_wheel_heater | 124 | 125 | 以 proto 为准，使用 125 |
| ClosuresState | 仅列 13 个字段 | 还包含 `is_user_present`、`center_display_state`、`sentry_mode_state`、`valet_mode`、`tonneau_*` 等 | 不在本文档范围，本次不填充 |
| ChargeState | 未列 `timestamp` | `timestamp = 44` | 当前已填充，保持 |
| ClimateState | 未列 `is_auto_conditioning_on` | `is_auto_conditioning_on = 136` | 当前已填充，保持 |

---

## 8. 实施落点

1. `simulator/sim_server.py`
   - 在 `TelemetryState` 初始数据、`generate_mock_frame()`、`generate_speed_only_frame()` 中补齐新增数据项。
   - 剧本驾驶阶段写入导航模拟数据；充电阶段写入已充入电量/增加里程。
2. `simulator/tesla_protocol/dispatcher.py`
   - 扩展 `_fill_drive_state()`、`_fill_location_state()`、`_fill_charge_state()`、`_fill_climate_state()`、`_fill_closures_state()`。
   - `_fill_location_state()` 默认返回上海坐标，`native_type=GCJ`，`gps_as_of`/`timestamp` 使用当前时间。
   - 默认 `getVehicleData`（未指定子状态）也会返回 LocationState。
   - 充电电压、电流、枪锁、线缆类型、剩余时间等由 `charging`、`charge_power_kw`、`battery_level` 推导，保证手动模式和剧本模式一致。
   - `chargingSetLimitAction` 同步 `charge_limit_soc`。
3. 兼容性
   - 新增字段均为 proto 已定义字段，旧客户端会按未知字段跳过，不影响现有 53B 旁路与小程序解析。

## 9. 验证建议

```powershell
cd simulator
py -3 -m py_compile sim_server.py tesla_protocol\dispatcher.py
py -3 -c "from tesla_protocol.pb import vehicle_pb2; print('proto ok')"
```

启动模拟器后，用 `tesla-control` 或小程序请求 `getVehicleData`，确认五类状态均能解析，且新增字段不破坏现有车速、SOC、温度、车门显示。LocationState 应能返回 20 个字段（含 `timestamp`）。
