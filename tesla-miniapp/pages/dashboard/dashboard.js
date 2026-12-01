// 主仪表页：BLE → TeslaClient（握手 + 加密轮询 + plain 回退）→ 车辆快照 → WXML 仪表
'use strict';

const config = require('../../config/index');
const { BleLink } = require('../../core/bleLink');
const { VehicleState } = require('../../core/vehicleState');
const { TeslaClient } = require('../../core/teslaClient');
const uiModel = require('../../core/uiModel');

const REDRAW_MS = 250;
const MAX_LOG = 40;
const DOUBLE_TAP_MS = 300;
const SPEED_TWEEN_MS = 180;
const STORAGE_VIN = 'vin';
const STORAGE_LAST_VEHICLE = 'lastVehicle';

function loadPrivKeyHex() {
  try {
    const secret = require('../../config/secret.js');
    return secret.CLIENT_KEY_HEX || '';
  } catch (e) {
    return '';
  }
}

// 读取上次成功连接的车辆（deviceId 在 Android 为 MAC、iOS 为本机 UUID，通常可跨启动复用）
function readLastVehicle() {
  try {
    const raw = wx.getStorageSync(STORAGE_LAST_VEHICLE);
    if (!raw) return null;
    const obj = typeof raw === 'string' ? JSON.parse(raw) : raw;
    if (!obj || typeof obj !== 'object' || !obj.deviceId) return null;
    return {
      vin: String(obj.vin || '').trim().toUpperCase(),
      deviceId: String(obj.deviceId),
      name: String(obj.name || ''),
      at: Number(obj.at) || 0,
    };
  } catch (e) {
    return null;
  }
}

// BLE 设备 → 列表项。WeChat 的 name 可能是缓存/车机自定义名，localName 才是广播名，
// 两个都展示，方便确认真车到底广播了什么。
function formatScanDevice(d) {
  const primary = d.localName || d.name || '';
  const secondary = d.name && d.localName && d.name !== d.localName ? d.name : '';
  return {
    deviceId: d.deviceId,
    title: primary || '(未命名设备)',
    meta: [secondary, d.deviceId].filter(Boolean).join(' · '),
    rssiText: typeof d.RSSI === 'number' && d.RSSI > -127 ? d.RSSI + ' dBm' : '',
    suggested: !!d.suggested,
  };
}

// ── 当前位置 ──────────────────────────────────────────────────────
const MAP_GEOCODER_URL = 'https://apis.map.qq.com/ws/geocoder/v1/';
const GEO_MIN_INTERVAL_MS = 30000;  // 两次请求的最小间隔（定位回调是秒级的）
const GEO_MIN_MOVE_M = 200;         // 移动超过该距离才重新解析地址
const GEO_REFRESH_MS = 300000;      // 静止时最长缓存 5 分钟
const GEO_QUOTA_RETRY_MS = 1800000; // 额度受限后冷却 30 分钟再自动重试（Key 恢复后无需等次日）
const STORAGE_GEO_QUOTA = 'geoQuotaAt'; // 额度受限的时间戳

function loadMapKey() {
  try {
    const secret = require('../../config/secret.js');
    return String(secret.MAP_KEY || '').trim();
  } catch (e) {
    return '';
  }
}

function fmtCoord(v) {
  return Number(v).toFixed(5);
}

// 两坐标点距离（米），用于节流逆地址解析
function distanceMeters(aLat, aLng, bLat, bLng) {
  const R = 6371000;
  const rad = Math.PI / 180;
  const dLat = (bLat - aLat) * rad;
  const dLng = (bLng - aLng) * rad;
  const h = Math.sin(dLat / 2) * Math.sin(dLat / 2)
    + Math.cos(aLat * rad) * Math.cos(bLat * rad) * Math.sin(dLng / 2) * Math.sin(dLng / 2);
  return 2 * R * Math.atan2(Math.sqrt(h), Math.sqrt(1 - h));
}

Page({
  data: {
    vin: '',
    showDebug: false,
    clock: '18:00',
    stateText: 'idle',
    connecting: false,
    statsText: '',
    logs: [],
    // 仪表 UI 模型由 WXML 渲染
    model: null,
    // 配钥浮层：phase = sending|waiting|ok|failed
    pair: { active: false, phase: '', title: '', sub: '', countdown: 0, sends: 0, maxSends: 0 },
    // 设备选择浮层：扫描到的 BLE 设备列表，由用户手动选择要连接的车
    scan: { active: false, devices: [], hint: '', targetsText: '' },
    // 当前位置：state = locating|ok|coord|denied，text 主文案，sub 副文案
    location: { state: 'locating', text: '定位中…', sub: '' },
  },

  onLoad() {
    this._mapKey = loadMapKey(); // 腾讯地图 Key（缺失时定位只显示经纬度）
    try {
      this._geoQuotaAt = Number(wx.getStorageSync(STORAGE_GEO_QUOTA)) || 0;
      wx.removeStorageSync('geoQuotaDate'); // 清理旧版按日期锁定的缓存
    } catch (e) {
      this._geoQuotaAt = 0;
    }
    // 上次连接过的车机：优先用它的 VIN，并在加载后自动重连
    this._lastVehicle = readLastVehicle();
    const vin = String((this._lastVehicle && this._lastVehicle.vin)
      || wx.getStorageSync(STORAGE_VIN) || config.CFG.VIN || '').trim().toUpperCase();
    this.setData({ vin });
    this.updateClock();
    this._clockTimer = setInterval(() => this.updateClock(), 1000);

    // 数据层
    this._vstate = new VehicleState();

    // BLE 链路
    this._link = new BleLink();
    // BleLink 的 [state] 日志与下面的 state 回调重复，过滤掉其余全部转发
    this._link.on('log', (m) => {
      if (m.indexOf('[state] ') !== 0) this.pushLog(m);
    });
    this._link.on('state', (s) => {
      this._vstate.setLink(s.state, s.detail);
      const busy = s.state === 'scanning' || s.state === 'connecting' || s.state === 'reconnecting';
      this.setData({
        stateText: s.state + (s.detail ? ' · ' + s.detail : ''),
        connecting: busy,
      });
      if (s.state === 'ready') {
        if (this.data.scan.active) this.setData({ 'scan.active': false });
        // 连接成功后记住这台车，下次启动直接重连
        const readyVin = String(this.data.vin || '').trim().toUpperCase();
        if (this._link.deviceId && readyVin) {
          const name = this._pendingDeviceName || (this._lastVehicle && this._lastVehicle.name) || '';
          this.saveLastVehicle(readyVin, this._link.deviceId, name);
          this._pendingDeviceName = '';
        }
      }
      this.pushLog('→ ' + s.state + ' ' + s.detail);
    });

    // 协议客户端：握手 → 加密轮询（明文旁路自动回退）
    this._client = new TeslaClient({
      link: this._link,
      vstate: this._vstate,
      vin: vin,
      privKeyHex: loadPrivKeyHex(),
      onLog: (m) => this.pushLog(m),
      onEvent: (ev) => this.onClientEvent(ev),
    });
    this._client.start();

    // 快照变化用于更新调试计数；仪表模型由定时器刷新以处理数据过期
    this._vstate.subscribe(() => {
      const st = this._link.stats;
      this.setData({ statsText: 'rx ' + st.rxBytes + 'B/' + st.rxFrames + '帧' });
    });

    // 缓存过上次车机就自动重连，省去每次手动扫描选择
    if (this._lastVehicle && this._lastVehicle.deviceId) {
      setTimeout(() => this.autoConnectLast(), 300);
    }

    // 注册到 App 层，小程序切后台（App.onHide）时自动清理 BLE + 定位，
    // 避免手机后台持续耗电。onUnload 时会先注销再自己清理，不会重复。
    this._registerAppCleanup();
  },

  onReady() {
    this.render();
    this._redrawTimer = setInterval(() => this.render(), REDRAW_MS);
  },

  // 页面可见时持续定位
  onShow() {
    this.startLocation();
  },

  // 页面被覆盖（如扫描弹窗）时停止定位，BLE 保持连接
  onHide() {
    this.stopLocation();
  },

  // 页面卸载：先注销 App 层的 cleanup，防止重复调用，再执行清理
  onUnload() {
    this._unregisterAppCleanup();
    this._fullCleanup();
  },

  // ── 清理注册（防止小程序切后台 / 页面卸载时 BLE 和定位一直耗电）──────
  _registerAppCleanup() {
    try {
      const app = getApp();
      const list = app.globalData._appCleanups = app.globalData._appCleanups || [];
      const fn = () => this._fullCleanup();
      list.push(fn);
      this._appCleanupFn = fn;
    } catch (e) { /* App 未就绪时忽略 */ }
  },

  _unregisterAppCleanup() {
    if (!this._appCleanupFn) return;
    try {
      const list = getApp().globalData._appCleanups;
      if (list) {
        const idx = list.indexOf(this._appCleanupFn);
        if (idx >= 0) list.splice(idx, 1);
      }
    } catch (e) { /* 忽略 */ }
    this._appCleanupFn = null;
  },

  // 完整清理：定时器 + 定位 + BLE 扫描 + 客户端轮询 + 断开连接
  _fullCleanup() {
    clearInterval(this._redrawTimer);
    clearInterval(this._clockTimer);
    clearTimeout(this._speedCommitTimer);
    this._scanSeq = (this._scanSeq || 0) + 1;
    this.stopLocation();
    if (this._link) this._link.stopScanNow();
    if (this._client) this._client.stop();
    if (this._link) this._link.disconnect();
  },

  updateClock() {
    const now = new Date();
    const clock = ('0' + now.getHours()).slice(-2) + ':' + ('0' + now.getMinutes()).slice(-2);
    if (clock !== this.data.clock) this.setData({ clock });
  },

  render() {
    const vs = this._vstate.get();
    const model = uiModel.build(vs);

    // 诊断日志（面板打开时每 2s 推到调试面板一次；关闭时连字符串都不拼）
    const now = Date.now();
    // if (this.data.showDebug && (!this._diagTimer || now - this._diagTimer > 2000)) {
    //   this._diagTimer = now;
    //   const driveFresh = model.ready && vs.fresh.drive;
    //   this.pushLog('[speed-diag] ready=' + model.ready
    //     + ' link=' + vs.link.state
    //     + ' fresh.drive=' + vs.fresh.drive
    //     + ' driveFresh=' + driveFresh
    //     + ' snap.speed=' + vs.snap.speedKmh
    //     + ' model.speedVal=' + model.drive.speedVal
    //     + ' model.speedText=' + model.drive.speedText
    //     + ' powerKw=' + vs.snap.motorPowerKw
    //     + ' t_drive_ts=' + (this._vstate._ts ? this._vstate._ts['drive'] : '?'));
    // }

    // 速度平滑过渡
    this._tweenSpeed(model);

    const json = JSON.stringify(model);
    if (json !== this._lastModelJson) {
      this._lastModelJson = json;
      this.setData({ model });
    }
    this.updatePairCountdown();
  },

  // ── 速度过渡动画（CSS @keyframes 方案） ────────────────────────
  // 状态机只有 idle / animating 两态。值变化时一次 setData 同时设置
  // main 层（旧值 + 离开动画）和 coming 层（新值 + 进入动画），CSS
  // @keyframes 直接从 from 关键帧开始播放，不依赖两帧预置，不会延迟。
  _tweenSpeed(model) {
    if (!model || !model.drive) return;
    const target = model.drive.speedVal;

    // 无有效速度 → 重置
    if (target === null || target === undefined) {
      this._speedState = null;
      model.drive.speedText = '--';
      model.drive.speedNextText = '--';
      model.drive.speedMainClass = 'speed-at-rest';
      model.drive.speedComingClass = 'speed-at-rest';
      return;
    }

    const targetInt = Math.round(target);

    // 首次初始化
    if (!this._speedState) {
      this._speedState = { main: targetInt, phase: 'idle' };
      model.drive.speedText = String(targetInt);
      model.drive.speedNextText = String(targetInt);
      model.drive.speedMainClass = 'speed-at-rest';
      model.drive.speedComingClass = 'speed-at-rest';
      return;
    }

    const st = this._speedState;

    // 动画进行中：保持当前帧（render 每 250ms 调一次，但 CSS animation 自己跑完）
    if (st.phase === 'animating') {
      model.drive.speedText = String(st.prevMain);
      model.drive.speedNextText = String(st.main);
      model.drive.speedMainClass = 'speed-leave-' + st.dir;
      model.drive.speedComingClass = 'speed-enter-' + st.dir;
      // 如果动画期间目标又变了，更新 coming
      if (targetInt !== st.main && targetInt !== st.prevMain) {
        st.main = targetInt;
        st.dir = targetInt > st.prevMain ? 'up' : 'down';
        model.drive.speedNextText = String(targetInt);
        model.drive.speedMainClass = 'speed-leave-' + st.dir;
        model.drive.speedComingClass = 'speed-enter-' + st.dir;
        clearTimeout(this._speedCommitTimer);
        this._speedCommitTimer = setTimeout(() => {
          this._finishSpeedAnim();
        }, SPEED_TWEEN_MS);
      }
      return;
    }

    // idle：值未变
    if (st.main === targetInt) {
      model.drive.speedText = String(targetInt);
      model.drive.speedNextText = String(targetInt);
      model.drive.speedMainClass = 'speed-at-rest';
      model.drive.speedComingClass = 'speed-at-rest';
      return;
    }

    // 值变化 → 立即启动动画
    const dir = targetInt > st.main ? 'up' : 'down';
    const prevMain = st.main;
    st.phase = 'animating';
    st.prevMain = prevMain;
    st.main = targetInt;
    st.dir = dir;
    model.drive.speedText = String(prevMain);
    model.drive.speedNextText = String(targetInt);
    model.drive.speedMainClass = 'speed-leave-' + dir;
    model.drive.speedComingClass = 'speed-enter-' + dir;

    clearTimeout(this._speedCommitTimer);
    this._speedCommitTimer = setTimeout(() => this._finishSpeedAnim(), SPEED_TWEEN_MS);
  },

  // 动画结束：把 coming 转正，回到 idle
  _finishSpeedAnim() {
    const st = this._speedState;
    if (!st || st.phase !== 'animating') return;
    st.phase = 'idle';
    delete st.prevMain;
    const fresh = uiModel.build(this._vstate.get());
    this._tweenSpeed(fresh);
    this.setData({ model: fresh });
  },

  // ── 配钥浮层 ──────────────────────────────────────────────────────
  setPair(patch) {
    this.setData({ pair: Object.assign({}, this.data.pair, patch) });
  },

  updatePairCountdown() {
    if (!this.data.pair.active || this.data.pair.phase !== 'waiting' || !this._pairDeadline) return;
    const left = Math.max(0, Math.ceil((this._pairDeadline - Date.now()) / 1000));
    if (left !== this.data.pair.countdown) this.setData({ 'pair.countdown': left });
  },

  // ── 客户端事件 ────────────────────────────────────────────────────
  onClientEvent(ev) {
    switch (ev.type) {
      case 'session':
        if (ev.ok) {
          this._pairDeadline = 0;
          this.setPair({ active: false });
          this.setData({ stateText: 'ready · 加密会话' });
        } else this.pushLog('会话失败: ' + (ev.reason || ''), true);
        break;
      case 'notPaired':
        this._pairDeadline = 0;
        this.setPair({ active: true, phase: 'sending', title: '钥匙未配对',
          sub: '正在向车端发送配钥请求…', sends: 0, countdown: 0 });
        this.pushLog('本机公钥未配对，进入配钥流程');
        this.setData({ stateText: 'ready · 未配对' });
        break;
      case 'pairing':
        this.onPairingEvent(ev);
        break;
      case 'plainFallback':
        this.setData({ stateText: 'ready · 直连模式' });
        break;
      case 'fault':
        // fault 已由客户端日志记录
        break;
      case 'error':
        if (ev.message === 'NO_KEY') this.pushLog('缺少私钥：请复制 config/secret.example.js 为 config/secret.js', true);
        break;
      default:
        break;
    }
  },

  onPairingEvent(ev) {
    switch (ev.phase) {
      case 'sending': {
        // 真车不一定回 OPERATIONSTATUS_WAIT（多数车型只在中控弹确认框），
        // 所以请求发出后就切到「贴卡倒计时」，不能一直停在发送态等回包。
        if (ev.sends <= 1) {
          const waitMs = ev.waitMs || config.CFG.PAIR_TAP_WINDOW_MS || 30000;
          this._pairDeadline = Date.now() + waitMs;
          this.setPair({
            phase: 'waiting', title: '请轻点钥匙卡',
            sub: '把钥匙卡贴到中控台读卡器，再按屏幕提示确认',
            sends: ev.sends, maxSends: ev.maxSends,
            countdown: Math.ceil(waitMs / 1000),
          });
        } else {
          this.setPair({ sends: ev.sends, maxSends: ev.maxSends });
        }
        break;
      }
      case 'waiting':
        // 车端已受理，等待贴卡确认（倒计时由 render 驱动）
        this._pairDeadline = Date.now() + (ev.waitMs || 0);
        this.setPair({ phase: 'waiting', title: '请轻点钥匙卡',
          sub: '在车端中控感应区轻点钥匙卡确认配钥', countdown: Math.ceil((ev.waitMs || 0) / 1000) });
        break;
      case 'ok':
        this._pairDeadline = 0;
        this.setPair({ phase: 'ok', title: '配钥成功', sub: '正在重新建立加密会话…' });
        setTimeout(() => { if (this.data.pair.phase === 'ok') this.setPair({ active: false }); }, 2500);
        break;
      case 'failed':
        this._pairDeadline = 0;
        this.setPair({ phase: 'failed', title: '配钥未完成',
          sub: '被车端拒绝（info=' + ev.info + '），稍后自动重试' });
        break;
      case 'roundRestart':
        this._pairDeadline = 0;
        this.setPair({ phase: 'sending', title: '钥匙未配对',
          sub: '重新向车端发送配钥请求…', countdown: 0 });
        break;
      default:
        break;
    }
  },

  // ── 当前位置（持续定位 + 逆地址解析） ────────────────────────────
  setLoc(patch) {
    this.setData({ location: Object.assign({}, this.data.location, patch) });
  },

  startLocation() {
    if (this._locStarted) return;
    if (typeof wx.startLocationUpdate !== 'function' || typeof wx.onLocationChange !== 'function') {
      this.setLoc({ state: 'denied', text: '当前微信版本不支持定位', sub: '' });
      return;
    }
    this._locStarted = true;
    if (!this._mapKey) {
      this.setLoc({ state: 'coord', text: '定位中…', sub: '未配置腾讯地图 Key' });
    } else {
      this.setLoc({ state: 'locating', text: '定位中…', sub: '' });
    }
    wx.startLocationUpdate({
      success: () => {
        // 位置变化通常 1s 一次，回调里再做节流
        wx.onLocationChange((res) => this.onLocationFix(res));
      },
      fail: (err) => {
        this._locStarted = false;
        const msg = (err && err.errMsg) || '';
        this.pushLog('[location] 启动失败: ' + msg, true);
        const denied = /auth|deny|denied|permission/i.test(msg);
        this.setLoc({
          state: 'denied',
          text: denied ? '未授权定位，点击设置' : '定位开启失败',
          sub: denied ? '' : msg,
        });
      },
    });
  },

  stopLocation() {
    if (!this._locStarted) return;
    this._locStarted = false;
    if (typeof wx.offLocationChange === 'function') {
      try { wx.offLocationChange(); } catch (e) { /* 忽略 */ }
    }
    if (typeof wx.stopLocationUpdate === 'function') {
      wx.stopLocationUpdate({ fail: () => {} });
    }
  },

  // 未授权时点击 → 打开设置；其他失败状态点击 → 清掉额度冷却并立即重试
  tapLocation() {
    const st = this.data.location.state;
    if (st === 'denied') {
      if (typeof wx.openSetting !== 'function') return;
      wx.openSetting({
        success: (res) => {
          if (res.authSetting && res.authSetting['scope.userLocation']) this.startLocation();
        },
        fail: () => {},
      });
      return;
    }
    if (!this._lastFix || this._geoPending) return;
    this._geoQuotaAt = 0;
    try { wx.removeStorageSync(STORAGE_GEO_QUOTA); } catch (e) { /* 忽略 */ }
    this._lastGeo = null;
    const lat = this._lastFix.lat;
    const lng = this._lastFix.lng;
    this.setLoc({ state: 'locating', text: '定位中…', sub: '正在重新获取地址…' });
    this.resolveAddress(lat, lng, fmtCoord(lat) + ', ' + fmtCoord(lng));
  },

  onLocationFix(res) {
    const lat = Number(res && res.latitude);
    const lng = Number(res && res.longitude);
    if (!isFinite(lat) || !isFinite(lng)) return;

    const coords = fmtCoord(lat) + ', ' + fmtCoord(lng);
    const moved = this._lastFix
      ? distanceMeters(this._lastFix.lat, this._lastFix.lng, lat, lng)
      : Infinity;
    this._lastFix = { lat, lng };

    // 主文案保持地址，副文案实时刷新坐标；没有地址时主文案直接显示坐标
    const st = this.data.location.state;
    if (st === 'ok') {
      if (this.data.location.sub !== coords) this.setLoc({ sub: coords });
    } else if (st === 'coord') {
      if (this.data.location.text !== coords) this.setLoc({ text: coords });
    } else {
      this.setLoc({ state: 'locating', text: '定位中…', sub: coords });
    }

    // 逆地址解析节流：首帧必查；之后移动 ≥200m 且距上次 ≥30s，或静止满 5 分钟
    const last = this._lastGeo;
    const now = Date.now();
    const due = !last
      || (moved >= GEO_MIN_MOVE_M && now - last.at >= GEO_MIN_INTERVAL_MS)
      || now - last.at >= GEO_REFRESH_MS;
    if (due) this.resolveAddress(lat, lng, coords);
  },

  resolveAddress(lat, lng, coords) {
    if (this._geoPending) return;
    // 额度受限冷却期内不发请求：到点自动重试，也可以点击定位块立即重试
    const sinceQuota = this._geoQuotaAt ? Date.now() - this._geoQuotaAt : 0;
    if (sinceQuota > 0 && sinceQuota < GEO_QUOTA_RETRY_MS) {
      this.setLoc({ state: 'coord', text: coords, sub: '地图额度受限，点击重试' });
      return;
    }
    this._lastGeo = { at: Date.now(), lat, lng };
    if (!this._mapKey) {
      this.setLoc({ state: 'coord', text: coords, sub: '未配置腾讯地图 Key' });
      return;
    }
    this._geoPending = true;
    wx.request({
      url: MAP_GEOCODER_URL,
      data: { location: lat + ',' + lng, key: this._mapKey, get_poi: 0, t: Date.now() },
      timeout: 6000,
      success: (resp) => {
        const body = (resp && resp.data) || {};
        const r = body.result || null;
        if (body.status !== 0 || !r) {
          const status = Number(body.status);
          const message = String(body.message || '');
          this.pushLog('[geo] status=' + status + ' ' + message, true);
          // 121/122/123：当日 / 当月 / 当年额度受限；记录时间戳，冷却 30 分钟后自动重试
          if (status === 121 || status === 122 || status === 123 || /每日调用量/.test(message)) {
            this._geoQuotaAt = Date.now();
            try { wx.setStorageSync(STORAGE_GEO_QUOTA, this._geoQuotaAt); } catch (e) { /* 忽略 */ }
            this.setLoc({ state: 'coord', text: coords, sub: '地图额度受限，点击重试' });
            return;
          }
          if (status === 120 || /每秒调用量/.test(message)) {
            this.setLoc({ state: 'coord', text: coords, sub: '地图请求过于频繁，稍后重试' });
            return;
          }
          this.setLoc({ state: 'coord', text: coords,
            sub: '地址解析失败(' + (message || status || '未知') + ')' });
          return;
        }
        const rec = r.formatted_addresses && r.formatted_addresses.recommend;
        this.setLoc({ state: 'ok', text: rec || r.address || coords, sub: coords });
      },
      fail: (err) => {
        const msg = (err && err.errMsg) || '未知错误';
        const hint = /domain/i.test(msg) ? '（未配置 request 合法域名）' : '';
        this.setLoc({ state: 'coord', text: coords, sub: '地址请求失败' + hint });
        this.pushLog('[geo] 请求失败: ' + msg, true);
      },
      complete: () => {
        this._geoPending = false;
      },
    });
  },

  // ── 连接控制 ──────────────────────────────────────────────────────
  // 顶栏「连接/断开」按钮：车锁状态只读，不再承担连接操作
  tapConnection() {
    const model = this.data.model;
    if (model && model.ready) this.tapDisconnect();
    else this.tapConnect();
  },

  normalizedVin() {
    const vin = String(this.data.vin || '').trim().toUpperCase();
    if (vin !== this.data.vin) this.setData({ vin });
    if (!/^[A-HJ-NPR-Z0-9]{11,17}$/.test(vin)) {
      this.pushLog('VIN 格式不合法：' + vin, true);
      return '';
    }
    return vin;
  },

  tapConnect() {
    const vin = this.normalizedVin();
    if (!vin) return;
    // 手动连接优先：先终止启动时的自动重连，避免两条流程并发
    if (this._autoConnecting) {
      this._autoConnecting = false;
      this._link.disconnect().then(() => this.startScan(), () => this.startScan());
      return;
    }
    this.startScan();
  },

  // 记住上次成功连接的车辆，下次启动直接连接，不再扫描选择
  saveLastVehicle(vin, deviceId, name) {
    const rec = { vin: vin, deviceId: deviceId, name: name || '', at: Date.now() };
    try {
      wx.setStorageSync(STORAGE_VIN, vin);
      wx.setStorageSync(STORAGE_LAST_VEHICLE, JSON.stringify(rec));
      this._lastVehicle = rec;
    } catch (e) {
      this.pushLog('保存上次车机失败: ' + e.message, true);
    }
  },

  // 启动时自动重连上次车机：先按 deviceId 直连，失败再按广播名扫描
  autoConnectLast() {
    const saved = this._lastVehicle;
    const vin = this.normalizedVin();
    if (!saved || !saved.deviceId || !vin) return;
    if (this._link.state !== 'idle') return;
    if (this._scanning || this.data.scan.active) return; // 用户已经手动开始扫描时不抢占
    this.pushLog('自动连接上次车机：' + (saved.name || saved.deviceId));
    this._autoConnecting = true;
    this._link.connectDevice(saved.deviceId, vin).catch((e) => {
      if (!this._autoConnecting) return; // 用户已手动接管，不再继续自动流程
      this.pushLog('直连上次设备失败（' + e.message + '），改为按广播名扫描', true);
      return this._link.connect(vin);
    }).catch((e) => {
      if (this._autoConnecting) this.pushLog('自动连接失败：' + e.message + '，请点击「连接」选择车辆', true);
    }).then(() => {
      this._autoConnecting = false;
    });
  },

  // 扫描所有 BLE 设备并列出，由用户手动选择要连接的车
  startScan() {
    const vin = this.normalizedVin();
    if (!vin) return;
    const seq = (this._scanSeq || 0) + 1;
    this._scanSeq = seq;
    this._scanning = true;
    const targets = this._link.targetNamesFor(vin);
    this.setData({
      scan: { active: true, devices: [], hint: '正在扫描附近的 BLE 设备…', targetsText: targets.join(' / ') },
    });
    this._link.scanDevices(vin, 10000, (list) => {
      if (this._scanSeq !== seq) return;
      this.setData({
        'scan.devices': list.map(formatScanDevice),
        'scan.hint': '扫描中… 已发现 ' + list.length + ' 个设备',
      });
    }).then((list) => {
      if (this._scanSeq !== seq) return;
      this._scanning = false;
      const devices = list.map(formatScanDevice);
      let hint;
      if (!devices.length) {
        hint = '没有扫描到带名称的 BLE 设备。请确认手机蓝牙已开启、定位权限已允许，车辆在附近并已唤醒。';
      } else if (devices.some((d) => d.suggested)) {
        hint = '已找到与 VIN 匹配的设备（标记“VIN 匹配”），轻触即可连接。';
      } else {
        hint = '未发现与 VIN 推导名称一致的设备。若列表中有你的车，直接轻触它连接即可。';
      }
      this.setData({ scan: { active: true, devices, hint, targetsText: targets.join(' / ') } });
    }).catch((e) => {
      if (this._scanSeq !== seq) return;
      this._scanning = false;
      this.setData({ 'scan.hint': '扫描失败：' + e.message });
      this.pushLog('扫描失败: ' + e.message, true);
    });
  },

  tapRescan() {
    this._scanSeq = (this._scanSeq || 0) + 1;
    this._link.stopScanNow();
    this.setData({ 'scan.hint': '正在重新扫描…' });
    setTimeout(() => {
      if (this.data.scan.active) this.startScan();
    }, 300);
  },

  tapCancelScan() {
    this._scanSeq = (this._scanSeq || 0) + 1;
    this._scanning = false;
    this._link.stopScanNow();
    this.setData({ 'scan.active': false });
  },

  tapPickDevice(e) {
    const deviceId = e.currentTarget.dataset.id;
    const vin = this.normalizedVin();
    if (!deviceId || !vin) return;
    const dev = (this.data.scan.devices || []).find((d) => d.deviceId === deviceId);
    this._scanSeq = (this._scanSeq || 0) + 1;
    this._scanning = false;
    this._link.stopScanNow();
    this.setData({ 'scan.active': false });
    this._pendingDeviceName = dev ? dev.title : '';
    this.pushLog('手动连接：' + (dev ? dev.title : deviceId));
    this._link.connectDevice(deviceId, vin)
      .catch((err) => {
        this._pendingDeviceName = '';
        this.pushLog('连接失败: ' + err.message, true);
      });
  },

  tapDisconnect() {
    this._link.disconnect().catch((e) => this.pushLog('断开失败: ' + e.message, true));
  },

  toggleDebug() {
    this.setData({ showDebug: !this.data.showDebug });
  },

  // 发布版隐藏日志入口：双击小汽车切换日志面板
  tapCar() {
    const now = Date.now();
    if (now - (this._lastCarTap || 0) <= DOUBLE_TAP_MS) {
      this._lastCarTap = 0;
      this.toggleDebug();
    } else {
      this._lastCarTap = now;
    }
  },

  // 日志始终输出到控制台（面板关闭也能看到出错原因）；面板打开时同时显示在界面上。
  // isError=true 用 console.error 输出，便于在控制台快速筛出报错。
  pushLog(line, isError) {
    const now = new Date();
    const ts = ('0' + now.getHours()).slice(-2) + ':' + ('0' + now.getMinutes()).slice(-2) + ':' + ('0' + now.getSeconds()).slice(-2);
    const text = ts + ' ' + line;
    if (isError) console.error('[tesla] ' + text);
    else console.log('[tesla] ' + text);
    if (!this.data.showDebug) return;
    this._logs = this._logs || [];
    this._logs.push(text);
    if (this._logs.length > MAX_LOG) this._logs.splice(0, this._logs.length - MAX_LOG);
    this.setData({ logs: this._logs.slice() });
  },

  // 调试用：客户端公钥
  clientPubHex() {
    return this._client ? this._client.pubHex() : '';
  },
});
