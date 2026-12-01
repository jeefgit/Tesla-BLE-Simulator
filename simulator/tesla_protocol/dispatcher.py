"""域路由与业务应答（解密后的应用层处理）。

只覆盖仪表场景需要的最小命令集，其余命令返回明确错误，不静默丢弃。
"""

from __future__ import annotations

import hashlib
import time
from dataclasses import dataclass

from .pb import car_server_pb2, common_pb2, errors_pb2, keys_pb2, vcsec_pb2, vehicle_pb2
from .session import DOMAIN_INFOTAINMENT, DOMAIN_VEHICLE_SECURITY

# UniversalMessage.MessageFault_E
FAULT_NONE = 0
FAULT_INVALID_COMMAND = 9
FAULT_DECODING = 10
FAULT_INVALID_DOMAINS = 8

# VCSEC.WhitelistOperation_information_E（只列本模拟器用得到的）
INFO_NONE = 0
INFO_WHITELIST_FULL = 4
INFO_NO_PERMISSION_TO_ADD = 5
INFO_INVALID_PUBLIC_KEY = 6
INFO_NO_PERMISSION_TO_REMOVE = 7
INFO_NO_PERMISSION_TO_CHANGE_PERMISSIONS = 8
INFO_PUBLIC_KEY_NOT_ON_WHITELIST = 12
INFO_ALREADY_ON_WHITELIST = 13
INFO_NO_PERMISSION_TO_ADD_UNLESS_ON_READER = 14


@dataclass
class DispatchResult:
    plaintext: bytes
    fault: int = FAULT_NONE


class Dispatcher:
    def __init__(self, vin: str, telemetry=None, logger=None, whitelist=None):
        self.vin = vin
        self.telemetry = telemetry
        self.log = logger or (lambda msg: None)
        self.climate_on = False
        # 车端白名单（VCSEC key store）。为 None 时退化为旧行为（不记录钥匙）
        self.whitelist = whitelist

    # ── 入口 ──────────────────────────────────────────────
    def handle(self, domain: int, plaintext: bytes, client_public: bytes = b"") -> DispatchResult:
        if domain == DOMAIN_INFOTAINMENT:
            return self._handle_infotainment(plaintext)
        if domain == DOMAIN_VEHICLE_SECURITY:
            return self._handle_vcsec(plaintext, client_public)
        return DispatchResult(b"", FAULT_INVALID_DOMAINS)

    def _data(self) -> dict:
        if self.telemetry is None:
            return {}
        try:
            return self.telemetry.get_data()
        except Exception:
            return {}

    def _update(self, **kwargs) -> None:
        if self.telemetry is None:
            return
        try:
            self.telemetry.update_data(**kwargs)
        except Exception:
            pass

    # ── Infotainment（CarServer.Action）────────────────────
    def _handle_infotainment(self, plaintext: bytes) -> DispatchResult:
        action = car_server_pb2.Action()
        try:
            action.ParseFromString(plaintext)
        except Exception as exc:
            self.log(f"[FAULT] CarServer.Action 解析失败: {exc}")
            return DispatchResult(b"", FAULT_DECODING)

        if not action.HasField("vehicleAction"):
            return self._ok_response()

        va = action.vehicleAction
        kind = va.WhichOneof("vehicle_action_msg")

        if kind == "getVehicleData":
            return self._handle_get_vehicle_data(va.getVehicleData)
        if kind == "chargingStartStopAction":
            return self._handle_charge_start_stop(va.chargingStartStopAction)
        if kind == "hvacAutoAction":
            self.climate_on = bool(va.hvacAutoAction.power_on)
            self.log(f"[GCM] HVAC {'ON' if self.climate_on else 'OFF'}")
            return self._ok_response()
        if kind == "chargingSetLimitAction":
            limit = int(va.chargingSetLimitAction.percent)
            self._update(charge_limit_soc=limit)
            self.log(f"[GCM] 充电上限设为 {limit}%")
            return self._ok_response()
        if kind == "vehicleControlHonkHornAction":
            self.log("[GCM] 鸣笛命令")
            return self._ok_response()
        if kind == "ping":
            resp = car_server_pb2.Response()
            resp.actionStatus.result = car_server_pb2.OPERATIONSTATUS_OK
            resp.ping.ping_id = va.ping.ping_id
            return DispatchResult(resp.SerializeToString())

        self.log(f"[FAULT] 未支持的 Infotainment 命令: {kind}")
        return self._error_response(f"unsupported command: {kind}")

    def _handle_get_vehicle_data(self, gvd) -> DispatchResult:
        want = {
            name
            for name in (
                "getChargeState",
                "getClimateState",
                "getDriveState",
                "getClosuresState",
                "getTirePressureState",
                "getLocationState",
            )
            if gvd.HasField(name)
        }
        if not want:
            want = {
                "getChargeState",
                "getClimateState",
                "getDriveState",
                "getClosuresState",
                "getTirePressureState",
                "getLocationState",
            }

        resp = car_server_pb2.Response()
        resp.actionStatus.result = car_server_pb2.OPERATIONSTATUS_OK
        vd = resp.vehicleData
        data = self._data()
        now = int(time.time())

        if "getDriveState" in want:
            self._fill_drive_state(vd.drive_state, data, now)
        if "getChargeState" in want:
            self._fill_charge_state(vd.charge_state, data, now)
        if "getClimateState" in want:
            self._fill_climate_state(vd.climate_state, data, now)
        if "getClosuresState" in want:
            self._fill_closures_state(vd.closures_state, data, now)
        if "getTirePressureState" in want:
            self._fill_tire_pressure_state(vd.tire_pressure_state, data, now)
        if "getLocationState" in want:
            self._fill_location_state(vd.location_state, data, now)

        return DispatchResult(resp.SerializeToString())

    # ── 各状态填充 ────────────────────────────────────────
    @staticmethod
    def _stamp(msg, now: int) -> None:
        msg.timestamp.seconds = now

    @staticmethod
    def _set_variant(msg, name: str, fallback: str) -> None:
        """设置 protobuf oneof 子消息（Void 变体）；名称不合法时回退。"""
        try:
            getattr(msg, name).SetInParent()
        except AttributeError:
            getattr(msg, fallback).SetInParent()

    def _fill_drive_state(self, ds, data: dict, now: int) -> None:
        gear = str(data.get("gear", "P"))[:1].upper()
        gear_field = {"P": "P", "R": "R", "N": "N", "D": "D"}.get(gear, "SNA")
        getattr(ds.shift_state, gear_field).SetInParent()
        # 车端字段单位是英里/小时（和真车一致），输入 mock_data 是 km/h
        speed_kmh = float(data.get("speed_kmh", 0.0))
        ds.speed_float = speed_kmh * 0.621371
        ds.speed = int(max(0, min(255, round(speed_kmh * 0.621371))))
        ds.power = int(round(float(data.get("motor_power_kw", 0.0))))
        ds.odometer_in_hundredths_of_a_mile = int(
            round(float(data.get("odometer_miles", 0.0)) * 100.0)
        )

        # 导航字段只在有导航时出现，避免无导航时伪造目的地
        if bool(data.get("route_active", False)):
            ds.active_route_destination = str(
                data.get("active_route_destination", "")
            )
            ds.active_route_minutes_to_arrival = float(
                data.get("active_route_minutes_to_arrival", 0.0)
            )
            ds.active_route_miles_to_arrival = float(
                data.get("active_route_miles_to_arrival", 0.0)
            )
            ds.active_route_traffic_minutes_delay = float(
                data.get("active_route_traffic_minutes_delay", 0.0)
            )
            ds.active_route_energy_at_arrival = float(
                data.get("active_route_energy_at_arrival", 0.0)
            )
            ds.active_route_coordinates.latitude = float(
                data.get("active_route_latitude", 0.0)
            )
            ds.active_route_coordinates.longitude = float(
                data.get("active_route_longitude", 0.0)
            )
        ds.last_route_update = int(now)
        ds.last_traffic_update.seconds = now
        ds.timestamp.seconds = now

    def _fill_charge_state(self, cs, data: dict, now: int) -> None:
        charging = bool(data.get("charging", False))
        fast = bool(data.get("fast_charger_present", False))
        power = float(data.get("charge_power_kw", 0.0))
        soc = int(data.get("battery_level", 0))
        limit = int(data.get("charge_limit_soc", 80))

        if charging:
            cs.charging_state.Charging.SetInParent()
        else:
            cs.charging_state.Disconnected.SetInParent()

        # 快充类型/品牌：默认交流慢充 SNA，可按数据项切换
        fast_type = str(data.get("fast_charger_type", "SNA"))
        fast_brand = str(data.get("fast_charger_brand", "SNA"))
        if fast and fast_type == "SNA":
            fast_type = "Supercharger"
        if fast and fast_brand == "SNA":
            fast_brand = "Tesla"
        self._set_variant(cs.fast_charger_type, fast_type, "SNA")
        self._set_variant(cs.fast_charger_brand, fast_brand, "SNA")
        cs.fast_charger_present = fast
        cs.max_range_charge_counter = int(
            data.get("max_range_charge_counter", 0)
        )

        # 电量与续航（车端 battery_range 单位是英里，输入 mock_data 是 km）
        cs.battery_level = soc
        cs.usable_battery_level = soc
        range_mi = float(data.get("battery_range_km", 0.0)) * 0.621371
        cs.battery_range = range_mi
        cs.ideal_battery_range = range_mi
        cs.est_battery_range = range_mi

        # 充电限值
        cs.charge_limit_soc = limit
        cs.charge_limit_soc_std = 80
        cs.charge_limit_soc_min = 50
        cs.charge_limit_soc_max = 100
        limit_reason = {
            "Unknown": 0,
            "None": 1,
            "Evse": 2,
            "BattTempLow": 3,
            "HighSoc": 4,
            "Cabin": 5,
        }
        cs.charge_limit_reason = limit_reason.get(
            str(data.get("charge_limit_reason", "None")), 1
        )

        # 充电功率与电气参数
        cs.charger_power = int(round(power))
        cs.charge_energy_added = float(data.get("charge_energy_added", 0.0))
        cs.charge_miles_added_rated = float(
            data.get("charge_miles_added_rated", 0.0)
        )
        cs.charge_miles_added_ideal = float(
            data.get("charge_miles_added_ideal", 0.0)
        )
        voltage = int(data.get("charger_voltage", 220 if charging else 0))
        actual_current = int(
            data.get(
                "charger_actual_current",
                round(power * 1000.0 / 220.0) if charging else 0,
            )
        )
        pilot_current = int(
            data.get("charger_pilot_current", 32)
        ) if charging else 0
        cs.charger_voltage = voltage
        cs.charger_actual_current = actual_current
        cs.charger_pilot_current = pilot_current
        cs.charger_phases = int(data.get("charger_phases", 1)) if charging else 0
        cs.charge_current_request = actual_current if charging else 0
        cs.charge_current_request_max = int(
            data.get("charge_current_request_max", 32)
        )
        cs.charging_amps = actual_current if charging else 0
        cs.charge_rate_mph = int(round(power * 3.5)) if charging else 0
        cs.charge_rate_mph_float = float(power * 3.5) if charging else 0.0
        cs.trip_charging = bool(data.get("trip_charging", False))

        # 预计剩余时间：按 60 kWh 电池估算
        minutes_full = 0
        minutes_limit = 0
        if charging and power > 0:
            pack_kwh = 60.0
            minutes_full = int(
                round((100 - soc) / 100.0 * pack_kwh / power * 60.0)
            )
            minutes_limit = int(
                round(max(0, limit - soc) / 100.0 * pack_kwh / power * 60.0)
            )
        cs.minutes_to_full_charge = minutes_full
        cs.minutes_to_charge_limit = minutes_limit

        # 充电口与线缆
        cs.charge_port_door_open = charging
        self._set_variant(
            cs.conn_charge_cable, "GB_AC" if charging else "SNA", "SNA"
        )
        self._set_variant(
            cs.charge_port_latch,
            "Engaged" if charging else "Disengaged",
            "Disengaged",
        )
        cs.charge_port_color = 2 if charging else 0  # Green / Off
        cs.charge_port_cold_weather_mode = bool(
            data.get("charge_port_cold_weather_mode", False)
        )
        cs.charge_cable_unlatched = bool(
            data.get("charge_cable_unlatched", False)
        )

        # 充电使能与预约
        cs.user_charge_enable_request = charging
        cs.charge_enable_request = charging
        cs.scheduled_charging_start_time = int(
            data.get("scheduled_charging_start_time", 0)
        )
        cs.scheduled_charging_pending = bool(
            data.get("scheduled_charging_pending", False)
        )
        cs.scheduled_departure_time.seconds = int(
            data.get("scheduled_departure_time", 0)
        )
        cs.scheduled_charging_mode = {
            "Off": 0,
            "StartAt": 1,
            "DepartBy": 2,
        }.get(str(data.get("scheduled_charging_mode", "Off")), 0)
        cs.scheduled_charging_start_time_minutes = int(
            data.get("scheduled_charging_start_time_minutes", 0)
        )
        cs.scheduled_departure_time_minutes = int(
            data.get("scheduled_departure_time_minutes", 0)
        )
        cs.preconditioning_enabled = bool(
            data.get("preconditioning_enabled", False)
        )

        # 托管充电（本模拟器不模拟光伏/电网调度）
        cs.managed_charging_active = bool(
            data.get("managed_charging_active", False)
        )
        cs.managed_charging_user_canceled = bool(
            data.get("managed_charging_user_canceled", False)
        )
        cs.managed_charging_start_time = int(
            data.get("managed_charging_start_time", 0)
        )
        solar_state = cs.managed_charging_state.charge_on_solar_state
        if cs.managed_charging_active:
            solar_state.charging_on_anything.SetInParent()
        else:
            solar_state.not_allowed.SetInParent()
        cs.timestamp.seconds = now

    def _fill_climate_state(self, cs, data: dict, now: int) -> None:
        cs.inside_temp_celsius = float(data.get("inside_temp", 0.0))
        cs.outside_temp_celsius = float(data.get("outside_temp", 0.0))
        cs.driver_temp_setting = 22.0
        cs.passenger_temp_setting = 22.0
        cs.left_temp_direction = int(data.get("left_temp_direction", 0))
        cs.right_temp_direction = int(data.get("right_temp_direction", 0))
        cs.is_front_defroster_on = bool(
            data.get("is_front_defroster_on", False)
        )
        cs.is_rear_defroster_on = bool(data.get("is_rear_defroster_on", False))
        cs.is_climate_on = self.climate_on
        cs.is_auto_conditioning_on = self.climate_on
        cs.fan_status = 3 if self.climate_on else 0
        cs.min_avail_temp_celsius = 15.0
        cs.max_avail_temp_celsius = 28.0

        seat_keys = (
            "seat_heater_left",
            "seat_heater_right",
            "seat_heater_rear_left",
            "seat_heater_rear_right",
            "seat_heater_rear_center",
            "seat_heater_rear_right_back",
            "seat_heater_rear_left_back",
            "seat_heater_third_row_right",
            "seat_heater_third_row_left",
        )
        for key in seat_keys:
            value = max(0, min(3, int(data.get(key, 0))))
            setattr(cs, key, value)

        cs.battery_heater = bool(data.get("battery_heater", False))
        cs.battery_heater_no_power = bool(
            data.get("battery_heater_no_power", False)
        )
        cs.steering_wheel_heater = bool(
            data.get("steering_wheel_heater", False)
        )
        cs.wiper_blade_heater = bool(data.get("wiper_blade_heater", False))
        cs.side_mirror_heaters = bool(data.get("side_mirror_heaters", False))
        cs.is_preconditioning = bool(data.get("is_preconditioning", False))
        cs.remote_heater_control_enabled = bool(
            data.get("remote_heater_control_enabled", True)
        )
        self._set_variant(
            cs.climate_keeper_mode,
            str(data.get("climate_keeper_mode", "Off")),
            "Off",
        )
        cs.timestamp.seconds = now

    def _fill_closures_state(self, cl, data: dict, now: int) -> None:
        cl.door_open_driver_front = bool(data.get("door_open_fl", False))
        cl.door_open_passenger_front = bool(data.get("door_open_fr", False))
        cl.door_open_driver_rear = bool(data.get("door_open_rl", False))
        cl.door_open_passenger_rear = bool(data.get("door_open_rr", False))
        cl.door_open_trunk_front = bool(data.get("door_open_trunk_front", False))
        cl.door_open_trunk_rear = bool(data.get("door_open_trunk_rear", False))
        cl.window_open_driver_front = bool(data.get("window_open_fl", False))
        cl.window_open_passenger_front = bool(
            data.get("window_open_fr", False)
        )
        cl.window_open_driver_rear = bool(data.get("window_open_rl", False))
        cl.window_open_passenger_rear = bool(
            data.get("window_open_rr", False)
        )
        self._set_variant(
            cl.sun_roof_state,
            str(data.get("sun_roof_state", "Closed")),
            "Closed",
        )
        cl.sun_roof_percent_open = int(
            data.get("sun_roof_percent_open", 0)
        )
        cl.locked = bool(data.get("locked", False))
        cl.timestamp.seconds = now

    def _fill_tire_pressure_state(self, tp, data: dict, now: int) -> None:
        tp.tpms_pressure_fl = float(data.get("tpms_fl", 0.0))
        tp.tpms_pressure_fr = float(data.get("tpms_fr", 0.0))
        tp.tpms_pressure_rl = float(data.get("tpms_rl", 0.0))
        tp.tpms_pressure_rr = float(data.get("tpms_rr", 0.0))
        tp.timestamp.seconds = now

    def _fill_location_state(self, ls, data: dict, now: int) -> None:
        latitude = float(data.get("latitude", 0.0))
        longitude = float(data.get("longitude", 0.0))
        heading = int(data.get("heading", 0))

        ls.latitude = latitude
        ls.longitude = longitude
        ls.heading = heading
        ls.gps_as_of = int(data.get("gps_as_of") or now)

        ls.native_location_supported = bool(
            data.get("native_location_supported", True)
        )
        ls.native_latitude = float(data.get("native_latitude", latitude))
        ls.native_longitude = float(data.get("native_longitude", longitude))
        self._set_variant(
            ls.native_type,
            str(data.get("native_type", "GCJ")),
            "WGS",
        )
        ls.corrected_latitude = float(
            data.get("corrected_latitude", latitude)
        )
        ls.corrected_longitude = float(
            data.get("corrected_longitude", longitude)
        )

        ls.homelink_nearby = bool(data.get("homelink_nearby", False))
        ls.location_name = str(data.get("location_name", ""))
        ls.geo_latitude = float(data.get("geo_latitude", latitude))
        ls.geo_longitude = float(data.get("geo_longitude", longitude))
        ls.geo_heading = float(data.get("geo_heading", heading))
        ls.geo_elevation = float(data.get("geo_elevation", 0.0))
        ls.geo_accuracy = float(data.get("geo_accuracy", 0.0))
        ls.estimated_gps_valid = bool(
            data.get("estimated_gps_valid", True)
        )
        ls.estimated_to_raw_distance = float(
            data.get("estimated_to_raw_distance", 0.0)
        )
        ls.timestamp.seconds = now

    def _handle_charge_start_stop(self, action) -> DispatchResult:
        kind = action.WhichOneof("charging_action") or "unknown"
        if kind in ("start", "start_standard", "start_max_range"):
            self._update(charging=True, charge_power_kw=7.2)
            self.log("[GCM] 开始充电")
        elif kind == "stop":
            self._update(charging=False, charge_power_kw=0.0)
            self.log("[GCM] 停止充电")
        else:
            self.log(f"[GCM] 充电命令: {kind}")
        return self._ok_response()

    @staticmethod
    def _ok_response() -> DispatchResult:
        resp = car_server_pb2.Response()
        resp.actionStatus.result = car_server_pb2.OPERATIONSTATUS_OK
        return DispatchResult(resp.SerializeToString())

    @staticmethod
    def _error_response(text: str) -> DispatchResult:
        resp = car_server_pb2.Response()
        resp.actionStatus.result = car_server_pb2.OPERATIONSTATUS_ERROR
        resp.actionStatus.result_reason.plain_text = text
        return DispatchResult(resp.SerializeToString(), FAULT_INVALID_COMMAND)

    # ── VCSEC（UnsignedMessage）──────────────────────────
    def _handle_vcsec(self, plaintext: bytes, client_public: bytes) -> DispatchResult:
        msg = vcsec_pb2.UnsignedMessage()
        try:
            msg.ParseFromString(plaintext)
        except Exception as exc:
            self.log(f"[FAULT] VCSEC.UnsignedMessage 解析失败: {exc}")
            return DispatchResult(b"", FAULT_DECODING)

        kind = msg.WhichOneof("sub_message")
        reply = vcsec_pb2.FromVCSECMessage()

        if kind == "InformationRequest":
            req_type = msg.InformationRequest.informationRequestType
            if req_type == vcsec_pb2.INFORMATION_REQUEST_TYPE_GET_STATUS:
                self._fill_vcsec_status(reply.vehicleStatus)
                return DispatchResult(reply.SerializeToString())
            if req_type == vcsec_pb2.INFORMATION_REQUEST_TYPE_GET_WHITELIST_INFO:
                info = reply.whitelistInfo
                entries = self.whitelist.entries() if self.whitelist is not None else []
                info.numberOfEntries = len(entries)
                for entry in entries:
                    info.whitelistEntries.add().publicKeySHA1 = entry.sha1
                info.slotMask = self.whitelist.slot_mask() if self.whitelist is not None else 0
                return DispatchResult(reply.SerializeToString())
            if req_type == vcsec_pb2.INFORMATION_REQUEST_TYPE_GET_WHITELIST_ENTRY_INFO:
                requested = self._requested_entry(msg.InformationRequest, client_public)
                if requested is None:
                    self.log("[VCSEC] 查询的白名单条目不存在")
                    reply.nominalError.genericError = errors_pb2.GENERICERROR_UNKNOWN
                    return DispatchResult(reply.SerializeToString(), FAULT_INVALID_COMMAND)
                self._fill_whitelist_entry(reply.whitelistEntryInfo, requested)
                return DispatchResult(reply.SerializeToString())
            self.log(f"[FAULT] 未支持的 VCSEC 信息请求: {req_type}")
            reply.nominalError.genericError = errors_pb2.GENERICERROR_UNKNOWN
            return DispatchResult(reply.SerializeToString(), FAULT_INVALID_COMMAND)

        if kind == "RKEAction":
            action = msg.RKEAction
            if action == vcsec_pb2.RKE_ACTION_LOCK:
                self._update(locked=True)
                self.log("[GCM] VCSEC 上锁")
            elif action == vcsec_pb2.RKE_ACTION_UNLOCK:
                self._update(locked=False)
                self.log("[GCM] VCSEC 解锁")
            reply.commandStatus.operationStatus = vcsec_pb2.OPERATIONSTATUS_OK
            return DispatchResult(reply.SerializeToString())

        if kind == "closureMoveRequest":
            self._apply_closure_moves(msg.closureMoveRequest)
            reply.commandStatus.operationStatus = vcsec_pb2.OPERATIONSTATUS_OK
            return DispatchResult(reply.SerializeToString())

        if kind == "WhitelistOperation":
            return self._handle_whitelist_operation(msg.WhitelistOperation, client_public, reply)

        self.log(f"[FAULT] 未支持的 VCSEC 命令: {kind}")
        reply.nominalError.genericError = errors_pb2.GENERICERROR_UNKNOWN
        return DispatchResult(reply.SerializeToString(), FAULT_INVALID_COMMAND)

    # ── 白名单操作（已配对钥匙的加密命令，对应官方 add-key/remove-key）──
    def _handle_whitelist_operation(self, op, client_public: bytes, reply) -> DispatchResult:
        sub = op.WhichOneof("sub_message")
        info = INFO_NONE
        self.log(f"[VCSEC] WhitelistOperation: {sub}")

        if self.whitelist is None:
            # 旧行为（未启用白名单模型）直接放行
            return self._whitelist_result(reply, INFO_NONE, client_public)

        signer = self.whitelist.find(client_public) if client_public else None
        signer_is_owner = signer is not None and signer.role == keys_pb2.ROLE_OWNER

        if sub in ("addKeyToWhitelistAndAddPermissions", "updateKeyAndPermissions"):
            change = getattr(op, sub)
            info = self._add_key(change, signer_is_owner)
        elif sub in ("addImpermanentKey", "addImpermanentKeyAndRemoveExisting"):
            change = getattr(op, sub)
            info = self._add_key(change, signer_is_owner)
        elif sub == "addPublicKeyToWhitelist":
            info = self._add_key_raw(
                bytes(op.addPublicKeyToWhitelist.PublicKeyRaw), keys_pb2.ROLE_NONE, signer_is_owner
            )
        elif sub == "addPermissionsToPublicKey":
            change = op.addPermissionsToPublicKey
            if not signer_is_owner:
                info = INFO_NO_PERMISSION_TO_CHANGE_PERMISSIONS
            elif not self.whitelist.set_role(
                bytes(change.key.PublicKeyRaw), int(change.keyRole)
            ):
                info = INFO_PUBLIC_KEY_NOT_ON_WHITELIST
        elif sub == "removePermissionsFromPublicKey":
            change = op.removePermissionsFromPublicKey
            if not signer_is_owner:
                info = INFO_NO_PERMISSION_TO_CHANGE_PERMISSIONS
            elif not self.whitelist.set_role(
                bytes(change.key.PublicKeyRaw), keys_pb2.ROLE_NONE
            ):
                info = INFO_PUBLIC_KEY_NOT_ON_WHITELIST
        elif sub == "removePublicKeyFromWhitelist":
            key = bytes(op.removePublicKeyFromWhitelist.PublicKeyRaw)
            if not signer_is_owner:
                info = INFO_NO_PERMISSION_TO_REMOVE
            elif not self.whitelist.remove(key):
                info = INFO_PUBLIC_KEY_NOT_ON_WHITELIST
        elif sub == "removeAllImpermanentKeys":
            # 模拟器不区分永久/临时钥匙
            info = INFO_NONE
        elif sub == "replaceKey":
            info = self._replace_key(op.replaceKey, signer_is_owner)
        else:
            info = 1  # WHITELISTOPERATION_INFORMATION_UNDOCUMENTED_ERROR
            self.log(f"[FAULT] 未支持的白名单操作: {sub}")

        return self._whitelist_result(reply, info, client_public)

    def _add_key(self, change, signer_is_owner: bool) -> int:
        if not signer_is_owner:
            return INFO_NO_PERMISSION_TO_ADD
        role = int(change.keyRole) if change.keyRole else keys_pb2.ROLE_NONE
        return self._add_key_raw(bytes(change.key.PublicKeyRaw), role, signer_is_owner)

    def _add_key_raw(self, public_key: bytes, role: int, signer_is_owner: bool) -> int:
        if not signer_is_owner:
            return INFO_NO_PERMISSION_TO_ADD
        if len(public_key) != 65 or public_key[0] != 0x04:
            return INFO_INVALID_PUBLIC_KEY
        if self.whitelist.contains(public_key):
            return INFO_ALREADY_ON_WHITELIST
        if self.whitelist.is_full():
            return INFO_WHITELIST_FULL
        if self.whitelist.add(public_key, role) is None:
            return INFO_WHITELIST_FULL
        return INFO_NONE

    def _replace_key(self, replace, signer_is_owner: bool) -> int:
        if not signer_is_owner:
            return INFO_NO_PERMISSION_TO_ADD
        old = None
        if replace.WhichOneof("keyToReplace") == "publicKeyToReplace":
            old = bytes(replace.publicKeyToReplace.PublicKeyRaw)
        elif replace.WhichOneof("keyToReplace") == "slotToReplace":
            entry = self.whitelist.find_by_slot(int(replace.slotToReplace))
            old = entry.public_key if entry else None
        if old is not None:
            self.whitelist.remove(old)
        new = bytes(replace.keyToAdd.PublicKeyRaw)
        return self._add_key_raw(new, int(replace.keyRole), signer_is_owner)

    @staticmethod
    def _whitelist_result(reply, info: int, client_public: bytes) -> DispatchResult:
        status = reply.commandStatus
        status.operationStatus = (
            vcsec_pb2.OPERATIONSTATUS_OK if info == INFO_NONE else vcsec_pb2.OPERATIONSTATUS_ERROR
        )
        wl = status.whitelistOperationStatus
        wl.whitelistOperationInformation = info
        wl.operationStatus = (
            vcsec_pb2.OPERATIONSTATUS_OK if info == INFO_NONE else vcsec_pb2.OPERATIONSTATUS_ERROR
        )
        if client_public:
            wl.signerOfOperation.publicKeySHA1 = hashlib.sha1(client_public).digest()
        return DispatchResult(reply.SerializeToString())

    def _requested_entry(self, request, client_public: bytes):
        if self.whitelist is None:
            return None
        kind = request.WhichOneof("key")
        if kind == "keyId":
            return self.whitelist.find_by_sha1(bytes(request.keyId.publicKeySHA1))
        if kind == "publicKey":
            return self.whitelist.find(bytes(request.publicKey))
        if kind == "slot":
            return self.whitelist.find_by_slot(int(request.slot))
        return self.whitelist.find(client_public) if client_public else None

    @staticmethod
    def _fill_whitelist_entry(entry, src) -> None:
        entry.keyId.publicKeySHA1 = src.sha1
        entry.publicKey.PublicKeyRaw = src.public_key
        entry.metadataForKey.keyFormFactor = src.form_factor
        entry.slot = src.slot
        entry.keyRole = src.role

    def _fill_vcsec_status(self, status) -> None:
        data = self._data()
        closures = status.closureStatuses
        mapping = (
            ("frontDriverDoor", "door_open_fl"),
            ("frontPassengerDoor", "door_open_fr"),
            ("rearDriverDoor", "door_open_rl"),
            ("rearPassengerDoor", "door_open_rr"),
            ("frontTrunk", "door_open_trunk_front"),
            ("rearTrunk", "door_open_trunk_rear"),
        )
        for field_name, key in mapping:
            is_open = bool(data.get(key, False))
            setattr(
                closures,
                field_name,
                vcsec_pb2.CLOSURESTATE_OPEN if is_open else vcsec_pb2.CLOSURESTATE_CLOSED,
            )
        status.vehicleLockState = (
            vcsec_pb2.VEHICLELOCKSTATE_LOCKED
            if data.get("locked", False)
            else vcsec_pb2.VEHICLELOCKSTATE_UNLOCKED
        )
        status.vehicleSleepStatus = vcsec_pb2.VEHICLE_SLEEP_STATUS_AWAKE
        status.userPresence = vcsec_pb2.VEHICLE_USER_PRESENCE_UNKNOWN

    def _apply_closure_moves(self, moves) -> None:
        mapping = (
            ("frontDriverDoor", "door_open_fl"),
            ("frontPassengerDoor", "door_open_fr"),
            ("rearDriverDoor", "door_open_rl"),
            ("rearPassengerDoor", "door_open_rr"),
            ("frontTrunk", "door_open_trunk_front"),
            ("rearTrunk", "door_open_trunk_rear"),
        )
        updates = {}
        for field_name, key in mapping:
            value = getattr(moves, field_name)
            if value == vcsec_pb2.CLOSURE_MOVE_TYPE_OPEN:
                updates[key] = True
            elif value == vcsec_pb2.CLOSURE_MOVE_TYPE_CLOSE:
                updates[key] = False
        if updates:
            self._update(**updates)
            self.log(f"[GCM] VCSEC 车门动作: {updates}")
