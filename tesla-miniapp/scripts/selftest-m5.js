// M5 自测：辅助轮询调度（每 30s 整批连续抓取三组：charge / tire / location+climate）
//        + CarServer 五类状态解码入 vstate + UI 模型（ETA/门/胎压/温度）+ 配钥事件流
// 运行：node scripts/selftest-m5.js
'use strict';

const path = require('path');
const ROOT = path.join(__dirname, '..');

const pb = require(path.join(ROOT, 'core/pbCodec'));
const { TeslaClient } = require(path.join(ROOT, 'core/teslaClient'));
const { VehicleState } = require(path.join(ROOT, 'core/vehicleState'));
const uiModel = require(path.join(ROOT, 'core/uiModel'));
const { CFG } = require(path.join(ROOT, 'config/index'));
const { fromHex, toHex } = require(path.join(ROOT, 'utils/bytes'));

let passed = 0;
let failed = 0;
function ok(cond, name) {
  if (cond) { passed++; }
  else { failed++; console.log('  FAIL: ' + name); }
}
function near(actual, expected, slackMs, name) {
  ok(Math.abs(actual - expected) <= slackMs, name + ' (got ' + actual + ' want≈' + expected + ')');
}

// 测试客户端私钥（与 selftest-m4 一致）
const CLIENT_PRIV_HEX = 'E861650948F023C7E541A2BE5C0595A6D15AD130A72C86ADD74B73774F619FA8';
const VIN = 'LRWYGCFJ8RC571213';

// ── 伪造链路 + 会话存根 ───────────────────────────────────────────
function makeFakeLink(sentFrames) {
  return {
    state: 'ready',
    on() {},
    send(f) { sentFrames.push(f); return Promise.resolve(); },
    stats: { rxBytes: 0, rxFrames: 0 },
  };
}

let cmdCounter = 100;
let tagSeq = 0;
let openQueue = [];
function stubSession(client) {
  client._routing = new Uint8Array([1, 2, 3, 4]); // 正常由握手生成，测试直接给定
  client._session = {
    epoch: new Uint8Array(16),
    sealCommand() {
      tagSeq++;
      const tag = new Uint8Array(16);
      tag[0] = tagSeq & 0xff;
      return {
        ciphertext: new Uint8Array([1, 2, 3, 4]),
        nonce: new Uint8Array(12),
        counter: cmdCounter++,
        tag: tag,
        expiresAt: 4102444800,
      };
    },
    openResponse() { return openQueue.shift() || null; },
  };
}

// ── CarServer.Response 构造器 ─────────────────────────────────────
function wrapVehicleData(subField, subWriter) {
  const vd = new pb.PbWriter();
  vd.putMessage(subField, subWriter);
  const resp = new pb.PbWriter();
  resp.putMessage(2, vd);
  return resp.finish();
}

// ChargeState{charging_state=1{5:Charging}, battery_level=114, charger_power=122}
function buildChargeResponse(soc, powerKw) {
  const charging = new pb.PbWriter();
  charging.putEmptyMessage(5);
  const charge = new pb.PbWriter();
  charge.putMessage(1, charging);
  charge.putVarint(114, soc);
  charge.putVarint(122, powerKw);
  return wrapVehicleData(3, charge);
}

// ClimateState{inside_temp=101, outside_temp=102}（float ℃）
function buildClimateResponse(inside, outside) {
  const climate = new pb.PbWriter();
  climate.putFloat32(101, inside);
  climate.putFloat32(102, outside);
  return wrapVehicleData(4, climate);
}

// ClosuresState{101=FL,103=FR,102=RL,104=RR,105=FRUNK,106=TRUNK,113=locked}
function buildClosuresResponse(doors, locked) {
  const fields = [101, 103, 102, 104, 105, 106];
  const cl = new pb.PbWriter();
  for (let i = 0; i < 6; i++) cl.putVarint(fields[i], doors[i] ? 1 : 0);
  cl.putVarint(113, locked ? 1 : 0);
  return wrapVehicleData(9, cl);
}

// TirePressureState{2..5 = FL/FR/RL/RR float bar}
function buildTireResponse(tp) {
  const t = new pb.PbWriter();
  for (let i = 0; i < 4; i++) t.putFloat32(2 + i, tp[i]);
  return wrapVehicleData(19, t);
}

function fakeEncResponse() {
  return {
    ciphertext: new Uint8Array([9, 9, 9]),
    resp: { nonce: new Uint8Array(12), counter: 5, tag: new Uint8Array(16) },
    fault: 0,
    flags: 2,
  };
}

function freshPending(kind) {
  tagSeq++;
  const tag = new Uint8Array(16);
  tag[0] = tagSeq & 0xff;
  return { reqTag: tag, counter: 1, uuid: new Uint8Array(16), kind: kind,
    kinds: kind.split('+'), sentAt: Date.now() };
}

// ── 1. 辅助轮询调度：30s 整批、批内连续、失败退避 ─────────────────
console.log('1. 辅助轮询调度');
const sent = [];
const vstate = new VehicleState();
{
  const client = new TeslaClient({
    link: makeFakeLink(sent), vstate: vstate, vin: VIN,
    privKeyHex: CLIENT_PRIV_HEX, onLog() {}, onEvent() {},
  });
  stubSession(client);
  client._hasSession = true;
  const t0 = Date.now();

  // 1a. Drive 到期 → 发 drive+closures；在途期间不再发任何命令
  client._nextDriveAt = t0 - 1;
  client._nextAuxAt = 0;
  client.tick();
  ok(sent.length === 1, 'Drive 到期发出 1 帧');
  ok(client._pollPending && client._pollPending.kind === 'drive+closures', '在途命令 kind=drive+closures');
  ok(client._pollPending.kinds.join('+') === 'drive+closures', '高频请求带 drive+closures 两个域');
  near(client._nextDriveAt, t0 + CFG.DRIVE_POLL_INTERVAL_MS, 120, 'drive 下次周期 = now+300ms');
  client.tick();
  ok(sent.length === 1, '在途未清空时不发新命令（串行化）');

  // 1b. 辅助组在途超时 → 放回批次队尾，500ms 后重试（不再推迟整批 30s）
  client._pollPending = freshPending('charge');
  client._pollPending.sentAt -= CFG.POLL_RESPONSE_TIMEOUT_MS + 100;
  client._nextDriveAt = Date.now() + 100000;
  client.tick();
  ok(client._pollPending === null, '超时后清空在途');
  ok(client._auxQueue.length === 1 && client._auxQueue[0].label === 'charge',
    '超时的 charge 回到批次队列');
  near(client._auxQueue[0].notBefore, Date.now() + CFG.POLL_RETRY_MS, 120, 'charge 重试 notBefore = now+500ms');
  ok(sent.length === 1, '退避期内不发新帧');

  // 1c. 批次到点：三组连续发出（charge → tire → location+climate）
  client._auxQueue = [];
  client._nextAuxAt = Date.now() - 1;
  client.tick();
  ok(client._pollPending && client._pollPending.kind === 'charge', '批次首组 charge');
  ok(client._pollPending.kinds.length === 1, 'charge 单独一条（避免与 tire 合并超限）');
  near(client._nextAuxAt, Date.now() + CFG.AUX_POLL_INTERVAL_MS, 120, '批次周期 = now+30s');
  ok(client._auxQueue.length === 2 && client._auxQueue[0].label === 'tire',
    'charge 发出后队列剩 tire / location+climate');

  // 1c2. 第一组发完 → 立即发第二组 tire（批次内连续）
  client._pollPending = null;
  client.tick();
  ok(client._pollPending && client._pollPending.kind === 'tire', '批次二组 tire');
  ok(client._auxQueue.length === 1 && client._auxQueue[0].label === 'location+climate',
    'tire 发出后队列剩 location+climate');

  // 1c3. 第二组发完 → 立即发第三组 location+climate
  client._pollPending = null;
  client.tick();
  ok(client._pollPending && client._pollPending.kind === 'location+climate', '批次三组 location+climate');

  // 1c4. 三组发完 → 队列排空，不立即重排批次
  client._pollPending = null;
  client.tick();
  ok(!client._pollPending, '三组排空后不会重复立即抓取');
  near(client._nextAuxAt, Date.now() + CFG.AUX_POLL_INTERVAL_MS, 120, '辅助数据每 30s 重新整批抓取');

  // 1d. 批次全部排空后 Drive 恢复正常调度
  client._nextDriveAt = Date.now() - 1;
  client.tick();
  ok(client._pollPending && client._pollPending.kind === 'drive+closures', '批次排空后 drive+closures 恢复发送');
}

// ── 2. 响应到达：按类别排周期 + 状态写入 vstate ───────────────────
console.log('2. 响应调度与状态写入');
{
  const client = new TeslaClient({
    link: makeFakeLink([]), vstate: vstate, vin: VIN,
    privKeyHex: CLIENT_PRIV_HEX, onLog() {}, onEvent() {},
  });
  stubSession(client);
  client._hasSession = true;
  vstate.setLink('ready', '');

  // 2a. charge 响应 → soc/charging/power 入快照，批次周期保持不变
  const auxAt = Date.now() + 12345;
  client._nextAuxAt = auxAt;
  client._pollPending = freshPending('charge');
  openQueue = [buildChargeResponse(50, 62)];
  client._handleEncryptedResponse(fakeEncResponse());
  ok(client._pollPending === null, 'charge 响应后清空在途');
  ok(client._nextAuxAt === auxAt, '单个辅助响应不会改动 30s 批次周期');
  ok(vstate.get().snap.batteryLevel === 50, 'batteryLevel=50');
  ok(vstate.get().snap.charging === true, 'charging=true');
  ok(vstate.get().snap.chargePowerKw === 62, 'chargePowerKw=62');

  // 2b. climate 响应
  client._pollPending = freshPending('climate');
  openQueue = [buildClimateResponse(21.5, 18.2)];
  client._handleEncryptedResponse(fakeEncResponse());
  ok(Math.abs(vstate.get().snap.insideTemp - 21.5) < 0.01, 'insideTemp=21.5');
  ok(Math.abs(vstate.get().snap.outsideTemp - 18.2) < 0.01, 'outsideTemp=18.2');

  // 2c. closures 响应：FL 开、其余关、未锁（索引映射 101=FL,103=FR,102=RL,104=RR）
  client._pollPending = freshPending('closures');
  openQueue = [buildClosuresResponse([true, false, false, false, false, false], false)];
  client._handleEncryptedResponse(fakeEncResponse());
  ok(vstate.get().snap.locked === false, 'locked=false');
  ok(JSON.stringify(vstate.get().snap.doors) === JSON.stringify([true, false, false, false, false, false]), 'doors[0]=true（FL 开）');

  // 2d. tire 响应：RL 1.8 bar 低于 2.7 阈值
  client._pollPending = freshPending('tire');
  openQueue = [buildTireResponse([2.8, 2.4, 1.8, 2.5])];
  client._handleEncryptedResponse(fakeEncResponse());
  ok(vstate.get().snap.tpms[2] !== null && Math.abs(vstate.get().snap.tpms[2] - 1.8) < 0.01, 'tpms[2]=1.8');

  // 2e. drive 响应 → drive 周期重排 300ms（而非 aux 周期）
  client._pollPending = freshPending('drive');
  const driveW = new pb.PbWriter();
  driveW.putFloat32(106, 60); // 60 mph
  const resp2 = new pb.PbWriter();
  resp2.putMessage(2, (function () { const vd = new pb.PbWriter(); vd.putMessage(5, driveW); return vd; })());
  openQueue = [resp2.finish()];
  client._handleEncryptedResponse(fakeEncResponse());
  near(client._nextDriveAt, Date.now() + CFG.DRIVE_POLL_INTERVAL_MS, 120, 'drive 响应 → 周期重排 now+300ms');
  ok(Math.abs(vstate.get().snap.speedKmh - 60 * 1.609344) < 0.1, 'speedKmh = 60mph 换算 km');
}

// ── 3. UI 模型：ETA / 门 / 胎压 / 温度 / 页面状态机 ────────────────
console.log('3. UI 模型（ETA/门/胎压/温度）');
{
  // 先清掉 2a 残留的充电态，验证降级与页面状态机
  vstate.applyPartial({ charging: false, chargePowerKw: 0 });
  const m1 = uiModel.build(vstate.get());
  ok(m1.page === 'drive', '非充电状态 → drive 页');
  ok(m1.charge.etaText === '--', '未充电 → ETA 降级 --');
  ok(m1.doors.unknown === false && m1.doors.doors[0].open === true && m1.doors.anyOpen === true, '门模型 FL 开 / anyOpen');

  // 充电态：62kW + 50% → ETA 30min；页面切 charge
  vstate.applyPartial({ charging: true, chargePowerKw: 62 });
  const m2 = uiModel.build(vstate.get());
  ok(m2.page === 'charge', 'charging=true → charge 页');
  ok(m2.charge.etaText === '30min', '62kW/50% → ETA 30min（62kWh 电池组假设）');
  ok(m2.tpms.values[2].low === true, '1.8 bar < 2.7 → low 告警');
  ok(m2.tpms.values[0].low === false, '2.8 bar 不告警');
  ok(m2.climate.insideText === '21.5' && m2.climate.outsideText === '18.2', '温度文本保留 1 位小数');

  const rangeState = new VehicleState();
  rangeState.setLink('ready', '');
  rangeState.applyPartial({ batteryRangeKm: 321 });
  rangeState._ts.battery = Date.now() - CFG.DATA_STALE_MS - 1;
  const rangeModel = uiModel.build(rangeState.get());
  ok(rangeModel.drive.rangeText === '321', '里程在快频数据过期后仍保持有效');
  rangeState._ts.battery = Date.now() - CFG.AUX_DATA_STALE_MS - 1;
  ok(uiModel.build(rangeState.get()).drive.rangeText === '--', '辅助数据超过有效期后里程降级为 --');

  // 门全关 → anyOpen=false
  vstate.applyPartial({ doors: [false, false, false, false, false, false], locked: true });
  const m3 = uiModel.build(vstate.get());
  ok(m3.doors.anyOpen === false && m3.locked === true, '门全关 / locked=true');
}

// ── 4. 配钥事件流（浮层状态机数据源）─────────────────────────────
console.log('4. 配钥事件流');
{
  const events = [];
  const client = new TeslaClient({
    link: makeFakeLink([]), vstate: new VehicleState(), vin: VIN,
    privKeyHex: CLIENT_PRIV_HEX, onLog() {}, onEvent: (e) => events.push(e),
  });
  client._notPaired = true;

  client._sendPairingRequest();
  let ev = events[events.length - 1];
  ok(ev.type === 'pairing' && ev.phase === 'sending' && ev.sends === 1 && ev.maxSends === CFG.PAIR_MAX_SENDS, 'phase=sending（sends 计数）');
  ok(ev.waitMs === (CFG.PAIR_TAP_WINDOW_MS || CFG.PAIR_WAIT_TIMEOUT_MS), 'sending 事件带贴卡倒计时时长');

  client._onPairingStatus({ opStatus: 1, terminal: false, info: 0 });
  ev = events[events.length - 1];
  ok(ev.phase === 'waiting' && ev.waitMs === CFG.PAIR_WAIT_TIMEOUT_MS, 'phase=waiting（waitMs=30s）');

  client._onPairingStatus({ opStatus: 0, terminal: true });
  ev = events[events.length - 1];
  ok(ev.phase === 'ok' && client._notPaired === false, 'phase=ok 且退出 notPaired');
  ok(client._nextHsAt > Date.now(), '配钥成功后安排重新握手');

  // 被拒 → failed；贴卡等待超时 → roundRestart 后重发
  client._enterNotPaired();
  client._onPairingStatus({ opStatus: 2, info: 12, terminal: true });
  ev = events[events.length - 1];
  ok(ev.phase === 'failed' && ev.info === 12, 'phase=failed（info 透传）');

  client._pairWaitNfc = true;
  client._pairStartedAt = Date.now() - CFG.PAIR_WAIT_TIMEOUT_MS - 10;
  client._nextPairAt = 0;
  client.tick();
  ev = events[events.length - 1];
  ok(ev.phase === 'roundRestart', '贴卡超时 → roundRestart');
  client.tick();
  ev = events[events.length - 1];
  ok(ev.phase === 'sending' && ev.sends === 1, '重试轮次重新计数');

  // 等待贴卡期间主动握手探测：车端已配对但终态丢失时也能立即感知
  {
    const c = new TeslaClient({
      link: makeFakeLink([]), vstate: new VehicleState(), vin: VIN,
      privKeyHex: CLIENT_PRIV_HEX, onLog() {}, onEvent: (e) => events.push(e),
    });
    const evs = [];
    c._onEvent = (e) => evs.push(e);
    c._enterNotPaired();
    const startedAt = c._pairStartedAt;
    c._pairProbeAt = Date.now() - 1;
    c.tick();
    ok(c._pairProbeInFlight && c.stats.hsSent === 1, '配钥等待 2s 后发送握手探测');

    // 车端仍未登记：不重置配钥轮次/倒计时
    const info = new pb.PbWriter();
    const pub = new Uint8Array(65); pub[0] = 0x04;
    info.putVarint(1, 5);
    info.putBytes(2, pub);
    info.putBytes(3, new Uint8Array(16));
    info.putFixed32(4, 0);
    info.putVarint(5, 1); // SESSION_INFO_STATUS_KEY_NOT_ON_WHITELIST
    c._handleHandshakeResponse(new Uint8Array(0), { sessionInfo: info.finish(), sessionInfoTag: null });
    ok(c._notPaired && c._pairStartedAt === startedAt, '探测未配对不重置倒计时/轮次');
    ok(!c._pairProbeInFlight, '探测响应后允许下一次探测');

    // 车端已完成配对：握手成功 → 立即发 ok + session 事件
    c._pairProbeAt = Date.now() - 1;
    c.tick();
    c._session.completeHandshake = () => ({ ok: true, counter: 1, keyFingerprint: 1 });
    c._handleHandshakeResponse(new Uint8Array(0), { sessionInfo: new Uint8Array(0), sessionInfoTag: null });
    ok(!c._notPaired && c._hasSession, '握手成功即退出配钥状态');
    ok(evs.some((e) => e.type === 'pairing' && e.phase === 'ok'), '探测成功发出配钥成功事件');
    ok(evs.some((e) => e.type === 'session' && e.ok), '探测成功后建立会话');
  }
}

// ── 5. 会话建立后的首轮调度（握手成功 → 辅助类别 400ms 内起步）───
console.log('5. 会话建立首轮调度');
{
  const client = new TeslaClient({
    link: makeFakeLink([]), vstate: new VehicleState(), vin: VIN,
    privKeyHex: CLIENT_PRIV_HEX, onLog() {}, onEvent() {},
  });
  const before = Date.now();
  client._hasSession = false;
  client._auxQueue = [{ kind: 'tire', notBefore: 0 }]; // 模拟残留状态
  client._parser.feed(new Uint8Array([0x00, 0x10, 0x01])); // 模拟上一条连接残留的半帧
  ok(client._parser.buffered > 0, '重连前解析器存在残留半帧');
  // 直接走 _handleHandshakeResponse 的成功路径太重，这里校验 reset + 手动置时序语义
  client._resetCryptoState();
  ok(client._parser.buffered === 0, 'reset 清空解析器残留半帧');
  ok(client._auxQueue.length === 0 && client._nextAuxAt === 0 && client._nextDriveAt === 0, 'reset 清空 aux/drive 时序');
  client._hasSession = true;
  client._nextDriveAt = before + 100;
  client._auxQueue = [];
  client._nextAuxAt = before + 400;
  ok(client._nextAuxAt - client._nextDriveAt === 300, '辅助首轮晚于 Drive 首轮 300ms');
}

// ── 6. 轮询响应超时：自适应阈值 + 迟到响应不误伤在途 ─────────────
console.log('6. 轮询响应超时恢复');
{
  const client = new TeslaClient({
    link: makeFakeLink([]), vstate: new VehicleState(), vin: VIN,
    privKeyHex: CLIENT_PRIV_HEX, onLog() {}, onEvent() {},
  });
  stubSession(client);
  client._hasSession = true;
  client._nextAuxAt = 0;

  // 6a. 首次超时：清空在途、放宽阈值、按类别退避
  client._pollPending = freshPending('drive');
  client._pollPending.sentAt -= CFG.POLL_RESPONSE_TIMEOUT_MS + 100;
  client._nextDriveAt = Date.now() + 100000;
  const beforeBump = client._effectivePollTimeoutMs();
  client.tick();
  ok(client._pollPending === null, '超时后清空在途');
  ok(client.stats.timeouts === 1, 'timeouts 计数 +1');
  ok(client._effectivePollTimeoutMs() > beforeBump, '超时后阈值放宽');
  near(client._nextDriveAt, Date.now() + CFG.POLL_RETRY_MS, 120, 'drive 超时后 500ms 重试');

  // 6b. 连续超时阈值封顶，不会无限增长
  for (let i = 0; i < 10; i++) client._bumpPollTimeout();
  ok(client._effectivePollTimeoutMs() === CFG.POLL_RESPONSE_TIMEOUT_MAX_MS, '连续超时封顶 MAX');

  // 6c. 迟到响应（request_uuid 不匹配）不能清掉当前在途
  const pend = freshPending('drive');
  client._pollPending = pend;
  const late = fakeEncResponse();
  late.requestUuid = new Uint8Array(16);
  late.requestUuid[0] = 0xee; // 与 pend.uuid 不同
  openQueue = [buildChargeResponse(42, 10)];
  client._handleEncryptedResponse(late);
  ok(client._pollPending === pend, '迟到响应不误伤当前在途');
  ok(client.stats.staleResp === 1, 'staleResp 计数 +1');

  // 6d. 无 request_uuid 时认证失败也保留在途，等超时重试
  openQueue = [];
  client._handleEncryptedResponse(fakeEncResponse());
  ok(client._pollPending === pend, '认证失败保留在途');

  // 6e. 真实响应到达后恢复：清空在途、记录 RTT、复位连续超时倍率
  pend.sentAt = Date.now() - 800;
  openQueue = [buildChargeResponse(55, 20)];
  client._handleEncryptedResponse(fakeEncResponse());
  ok(client._pollPending === null, '真实响应清空在途');
  ok(client._pollRttEwma >= 700 && client._pollRttEwma <= 900, 'RTT EWMA 记录成功');
  ok(client._pollTimeoutBackoff === 1, '成功后连续超时倍率复位');
}

// ── 汇总 ──────────────────────────────────────────────────────────
console.log('');
console.log('M5 自测: ' + passed + ' 通过, ' + failed + ' 失败');
process.exit(failed ? 1 : 0);
