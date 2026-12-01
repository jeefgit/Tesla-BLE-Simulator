# 特斯拉 BLE 配钥（add-key / add-key-request）

本文说明「真实 Tesla BLE 配钥」在本仓库模拟器与 ESP32 固件里的实现方式，
以及如何在模拟器和真车上操作。协议细节全部对照官方
[`teslamotors/vehicle-command`](https://github.com/teslamotors/vehicle-command)
源码（`pkg/vehicle/security.go`、`pkg/vehicle/vcsec.go`、
`cmd/tesla-control/commands.go`）与本仓库 vendored 的 `.proto`。

---

## 1. 两条配钥路径

| 路径 | 适用场景 | 是否加密 | 是否需要刷卡 |
| --- | --- | --- | --- |
| `add-key-request` | 客户端公钥**尚未**登记 | 否，明文数据报 | 是（中控台轻点 NFC 钥匙卡） |
| `add-key` | 已有 **OWNER** 钥匙，替别人加钥匙 | 是，走正常 ECDH/AES-GCM 会话 | 否 |

### 1.1 add-key-request（未配对引导）

官方实现（`pkg/vehicle/security.go::SendAddKeyRequestWithRole`）：

```go
encodedPayload, _ := proto.Marshal(addKeyPayload(publicKey, role, formFactor))
envelope := &vcsec.ToVCSECMessage{SignedMessage: &vcsec.SignedMessage{
    ProtobufMessageAsBytes: encodedPayload,
    SignatureType:          vcsec.SignatureType_SIGNATURE_TYPE_PRESENT_KEY,
}}
encodedEnvelope, _ := proto.Marshal(envelope)
return v.conn.Send(ctx, encodedEnvelope)   // 明文，不经加密会话
```

要点：

- **`SIGNATURE_TYPE_PRESENT_KEY` 不是 ECDSA 签名**。`SignedMessage` 里根本没有
  签名字段，这个枚举只是告诉 VCSEC「这是钥匙登记请求，需要本地实体授权」。
- 车辆收到后进入「等待本地实体授权」状态，先回
  `CommandStatus{operationStatus = OPERATIONSTATUS_WAIT}`（部分真车实测不回这条）；
  车主**把 NFC 卡贴到中控台读卡区后，屏幕才会弹出「是否添加钥匙」确认框**，
  确认后再回终态 `CommandStatus{whitelistOperationStatus = ...}`。
  **贴卡前中控屏不会提前提示**，这是真车与模拟器最容易被误判的差异。
- 未配对公钥握手时，车辆可能回协议 fault（`fault=3 UNKNOWN_KEY_ID`，含义是
  「车端不认识本机公钥」），也可能回
  `SessionInfo{status = SESSION_INFO_STATUS_KEY_NOT_ON_WHITELIST}`，
  两者都等价于官方客户端的 `ErrKeyNotPaired`。

报文（wire 字段号）：

```
ToVCSECMessage        field 1  signedMessage
  SignedMessage       field 2  protobufMessageAsBytes
                      field 3  signatureType (=2 PRESENT_KEY)
    UnsignedMessage   field 16 WhitelistOperation
      WhitelistOperation
                      field 5  addKeyToWhitelistAndAddPermissions (PermissionChange)
                      field 6  metadataForKey (KeyMetadata)
        PermissionChange
                      field 1  key (PublicKey)
                      field 4  keyRole (Keys.Role: 2=OWNER, 3=DRIVER)
        KeyMetadata   field 1  keyFormFactor (本仓库用 9=CLOUD_KEY；7=ANDROID_DEVICE)
```

### 1.2 add-key（已配对的常规流程）

`UnsignedMessage{WhitelistOperation{addKeyToWhitelistAndAddPermissions}}`
经加密会话发送，由车端 dispatcher 处理，不需要刷卡（见 `tesla_protocol/dispatcher.py`
与 ESP32 的会话命令路径）。

---

## 2. 模拟器侧实现

| 模块 | 作用 |
| --- | --- |
| `tesla_protocol/whitelist.py` | 车端钥匙库：槽位、角色、KeyFormFactor、SHA1(keyId) |
| `tesla_protocol/pairing.py` | add-key-request 明文信封解析 + 刷卡授权状态机 |
| `tesla_protocol/server.py` | 握手时校验白名单、回 `status=1`；接入明文信封；`poll_events()` |
| `tesla_protocol/dispatcher.py` | 加密会话里的 `WhitelistOperation` 增删改查 + OWNER 权限校验 |
| `sim_server.py` | GUI「🔑 轻点钥匙卡」按钮、白名单钥匙管理/删除、`--pair-auto`、`--pair-timeout` |

握手行为：

- `--client-pub` 指定白名单（`run.bat` 默认启用）时，**只有白名单里的公钥能握手成功**；
  其他公钥收到 `SessionInfo{status=1}`（无 HMAC tag）。
- 不传 `--client-pub` 时兼容旧行为：任何合法公钥握手后自动登记为 OWNER。

配钥终态 `WhitelistOperation_information_E` 对照（常用）：

| info | 含义 | ESP32 日志 |
| --- | --- | --- |
| 0 | 成功，已写入白名单 | ✅ 配钥成功，重新握手 |
| 4 | 白名单已满 | 需先删除一把钥匙 |
| 5 | 无权添加（当前钥匙非 OWNER） | 用 OWNER 钥匙操作 |
| 13 | 该公钥已在白名单 | 直接重新握手 |
| 24 | 车主拒绝（UI DENIED） | 重新发起或人工授权 |
| 25 | 等待刷卡超时 | 重新发起（`--pair-timeout` 可调） |

### 2.1 操作步骤（模拟器）

1. 正常启动：`run.bat`（带 `--client-pub`，未登记公钥会被拒绝，进入配钥流程）。
2. ESP32 串口出现 `[PAIR] 本机公钥不在车端白名单，准备发送 add-key-request`。
3. 模拟器日志出现 `[PAIR] ⏳ 车辆等待刷卡：pub=… role=OWNER`，同时**自动弹出
   「🔑 BLE 配钥授权」窗口**；控制栏下方独立的「配钥授权」横幅变红并启用
   「🔑 轻点钥匙卡（批准）」/「拒绝」按钮（该横幅单独占一行，不会被控制栏挤掉）。
4. 在弹窗中点击「🔑 轻点钥匙卡（批准）」（等价于中控台刷卡）：
   - 日志 `[PAIR] NFC 卡授权通过 … slot=N`；
   - ESP32 收到终态 `operationStatus=0 info=0`，300ms 后重新握手，随后进入正常遥测轮询。
5. 若点击「拒绝」或 300s 内未刷卡，车辆回 `UI_DENIED` / `TIMED_OUT_WAITING_FOR_TAP`，
   弹窗自动关闭。

> **没有弹出授权窗口？** 按顺序排查：
> 1. 模拟器需是**含配钥功能的新版本**（改完代码后要重启 `run.bat`，旧进程不会热更新）；
> 2. 模拟器日志是否有 `[CRYPTO] 客户端公钥不在白名单…`；
>    - 没有，而是 `[CRYPTO] 握手成功 …（已在白名单，无需配钥刷卡）` → ESP32 公钥仍在白名单里
>      （当前钥匙已配对，不需要再配钥），换一把新钥匙或把 `run.bat` 的 `CLIENT_PUB` 改成别的公钥；
> 3. 有拒绝日志但没有 `[PAIR] 收到配钥请求` → ESP32 固件还是旧版本（未烧录含
>    `add-key-request` 的新固件），此时它只会反复握手，不会发配钥请求；
> 4. 都正常但仍无弹窗 → 看模拟器日志里有没有 `[GUI] 配钥授权弹窗创建失败`；
>    即使弹窗被系统限制，主界面控制栏下方的「配钥授权」横幅也一定会变红可点击。

命令行替代方案：

```bat
py sim_server.py --client-pub <130位hex> --pair-auto
```

`--pair-auto` 收到 add-key-request 立即授权（不模拟刷卡），适合脚本化联调；
`--pair-timeout`（默认 300s）控制等待刷卡超时。

### 2.2 删除白名单钥匙（模拟「删除钥匙 / 解绑」）

配钥授权横幅右侧新增「🗑 白名单管理」按钮，点击后打开车端白名单列表
（槽位 / SHA1 keyId / 角色 / KeyFormFactor），每把钥匙右侧有「删除」按钮。

删除行为与真车一致：

1. 从 VCSEC key store 移除该钥匙，释放槽位；
2. 若该钥匙当前有加密会话，立即清空，后续命令不再被接受；
3. 该客户端再次握手会收到 `SessionInfo{status=KEY_NOT_ON_WHITELIST}`，
   随后可重新走 `add-key-request` + 界面刷卡配钥流程。

> 删除只对本次运行生效：重启模拟器时，`--client-pub`（`run.bat` 的 `CLIENT_PUB`）
> 指定的钥匙会重新登记。
>
> 未启用 `--client-pub`（兼容模式）时，删除的钥匙下次握手会被自动重新登记，
> 日志会给出提示；要让删除在运行期间真正生效，请用 `run.bat` 启动（默认带 `--client-pub`）。

---

## 3. ESP32 固件侧实现

相关文件：

- `include/config.h`：`CFG_TESLA_PAIR_ON_DENIED`、`CFG_TESLA_PAIR_RETRY_MS`、
  `CFG_TESLA_PAIR_MAX_SENDS`、`CFG_TESLA_PAIR_ROLE`、`CFG_TESLA_PAIR_FORM_FACTOR`
- `src/tesla/TeslaCrypto.cpp`：`buildPairingRequest()`、握手 `status=1` 回调、
  未握手时放行 VCSEC 明文状态帧、`parsePairingStatus()`
- `src/tesla/TeslaClient.cpp`：`onNotPaired()` / `sendPairingRequest()` /
  `onPairingStatus()` 调度

流程：

```
连接 → 握手 → 车辆回 status=1
     → 发 add-key-request（明文，最多 CFG_TESLA_PAIR_MAX_SENDS 次）
     → 车辆回 WAIT（串口提示「请在中控台轻点 NFC 钥匙卡」）
     → 刷卡 → 车辆主动回终态 WhitelistOperation_status
     → info=0 → 重新握手 → 会话建立 → GetVehicleData 轮询
```

固件不会在未握手时解析任何业务数据（`ready()` 仍为 false，仪表保持降级显示），
仅放行 VCSEC 域的配钥状态帧。

换新钥匙的完整步骤：

1. 修改 `include/secrets/tesla_client_key.h` 的私钥（或删除该文件改用随机密钥）；
2. 串口会打印新的 65 字节公钥 `pub=...`；
3. 若要让模拟器拒绝该公钥并走配钥流程，重新生成 `run.bat` 里的 `CLIENT_PUB`
   （指向**旧**钥匙）或直接留空/改成一个占位公钥；
4. 烧录（用户自行执行）→ 连接模拟器 → 自动 add-key-request → 界面刷卡授权；
5. 授权后同一会话即可正常握手。

---

## 4. 真车操作参考

真车必须用官方工具或自行实现相同的明文信封，且 **BLE 只能走 VCSEC 域**。

### 4.1 生成密钥对（三种方式，任选其一）

**方式 A：官方 `tesla-keygen`（推荐，私钥存系统钥匙串）**

```bash
export TESLA_KEY_NAME=$(whoami)      # Windows PowerShell: $env:TESLA_KEY_NAME="$env:USERNAME"
export TESLA_VIN=<你的 VIN>          # Windows PowerShell: $env:TESLA_VIN="<你的 VIN>"

tesla-keygen create > public_key.pem                          # 生成私钥（写钥匙串）+ 公钥 PEM
tesla-keygen export > private_key.pem                         # 需要导出私钥时（EC PRIVATE KEY PEM）
```

> 注意：`tesla-control` **没有** `generate-key` 子命令；密钥生成由同仓库的
> `tesla-keygen` 工具完成（`create|delete|export|migrate`）。

**方式 B：本地 Python 直接生成原始密钥（本仓库/ESP32 用这种）**

ESP32 需要的是 32 字节私钥 hex（`CFG_TESLA_CLIENT_KEY_HEX`），公钥是
`0x04 || X || Y` 的 65 字节（130 位 hex）：

```bash
py -3 -c "from cryptography.hazmat.primitives.asymmetric import ec; from cryptography.hazmat.primitives import serialization as s; k=ec.generate_private_key(ec.SECP256R1()); print(f'{k.private_numbers().private_value:064X}'); print(k.public_key().public_bytes(s.Encoding.X962, s.PublicFormat.UncompressedPoint).hex())"
```

第一行私钥 → 写入 `TESLA-DASHBOARD/include/secrets/tesla_client_key.h`；
第二行公钥 → 就是需要登记到车机的 65 字节公钥（固件启动时也会打印 `pub=...`）。

**方式 C：OpenSSL（Git Bash / WSL）**

```bash
openssl ecparam -name prime256v1 -genkey -noout -out private_key.pem
openssl ec -in private_key.pem -pubout -out public_key.pem
```

**把官方 PEM 转成 ESP32 需要的 hex**（方式 A/C 生成后转换）：

```bash
py -3 -c "from cryptography.hazmat.primitives import serialization as s; k=s.load_pem_private_key(open('private_key.pem','rb').read(),None); print(f'{k.private_numbers().private_value:064X}'); print(k.public_key().public_bytes(s.Encoding.X962,s.PublicFormat.UncompressedPoint).hex())"
```

三种方式生成的密钥对在协议层完全等价（P-256 / prime256v1），区别只在存储形式：
官方工具放系统钥匙串，本仓库直接写 hex 进固件。

### 4.2 发起配钥请求

```bash
# 未配对引导：车上中控台会提示「轻点 NFC 钥匙卡」，刷卡后钥匙写入白名单
tesla-control -ble add-key-request public_key.pem owner android_device

# 已配对的 OWNER 钥匙远程加钥（不需要刷卡）
tesla-control -ble -key-file private_key.pem add-key public_key.pem driver android_device

# 查看白名单（不需要私钥） / 删除某把钥匙（需要 OWNER 私钥）
tesla-control -ble list-keys
tesla-control -ble -key-file private_key.pem remove-key public_key.pem
```

`ROLE`：`owner | driver | fm | vehicle_monitor | charging_manager`
`FORM_FACTOR`：`nfc_card | ios_device | android_device | cloud_key`

`add-key-request` 的 `PUBLIC_KEY` 参数可以是**公钥文件**，也可以是**私钥文件**
（工具会自行推导公钥）。

### 4.3 用 ESP32 直接给真车配钥

本仓库固件已经内置同一条官方流程，可以不借助电脑：

1. 把方式 B 生成的私钥写入 `include/secrets/tesla_client_key.h` 并烧录（烧录请自行执行）；
2. 串口确认打印 `[CRYPTO] 客户端密钥就绪 pub=...`，记下这串公钥；
3. 车辆通电、中控屏保持亮起，ESP32 连接车机 BLE；
4. 固件握手被拒（`fault=3`）后自动发 `add-key-request`；
5. **看 ESP32 屏幕**：出现 `ADD NEW KEY / TAP CARD` 卡片和 30 秒倒计时时，
   立刻把 NFC 卡贴到中控台读卡区（杯托后、扶手箱前）；
6. 中控屏弹出「是否添加新钥匙」→ 点确认；ESP32 屏幕变成绿色的
   `KEY ADDED`，随后自动重新握手，进入正常遥测。

> 注意：真车**不存在** `--pair-auto`，授权只能由车主在中控台完成。
> 配钥是不可逆的授权行为；公钥一旦登记，持有对应私钥的设备即可控车。
> 生产环境请把私钥放进 ESP32 的 NVS 加密分区或硬件安全芯片，
> 不要把真实私钥提交进代码仓库（`secrets/` 已在 `.gitignore` 中）。

### 4.4 真车「发了 add-key-request 但车机没反应」怎么查

先确认报文本身没问题（固件信封已逐字节对齐官方实现）：

```bat
py -3 _tmp_pair_frame_check.py
```

输出应为：

```
官方 pb2 编码 : 86B
固件手写编码 : 86B
带长度前缀后 : 88B
长度前缀     : 0056
RESULT: IDENTICAL —— 信封与官方 vehicle-command 完全一致
```

即 `0a54 1250 8201 4d2a...1802`（`0x0A54` 后的 `0x0A` = field1、`0x12` = SignedMessage field2、
`0x82 0x01` = UnsignedMessage field16、`0x2a` = WhitelistOperation field5、
`0x32` = metadataForKey field6、`0x18 0x02` = signatureType=PRESENT_KEY）。
**这 5 个关键点（PRESENT_KEY=2 / 65B 0x04 公钥 / ROLE_OWNER=2 / CLOUD_KEY=9 / 2 字节大端长度）全部满足。**

排查看串口日志（按顺序判断）：

| 串口现象 | 结论 / 处理 |
| --- | --- |
| 没有 `BLE 已连接: S……C` | 没连上车：查 `CFG_TESLA_VIN` 与实车 VIN 是否一致（广播名 `S+sha1(VIN)[:16]+C`） |
| `[CRYPTO] 车辆不认识本机公钥 fault=3` | 正常（未配对）：`fault=3` 是 `MESSAGEFAULT_ERROR_UNKNOWN_KEY_ID`，不是签名错误；固件会立刻转去发 add-key-request |
| 有连接但没有 `[PAIR] 已发送 add-key-request` | 固件尚未收到车端明确的未配对信号；握手无响应会继续重试，不会自动发起配钥。检查车端是否唤醒、通知是否到达及 VIN/密钥是否匹配 |
| 有 `已发送`，但没有 `[PAIR] 配钥状态 operationStatus=1` | **真车通常就不回 WAIT**，不是没受理；直接按下一步贴卡 |
| 贴卡后中控屏弹出「是否添加钥匙」 | 正常：在屏幕上点确认 |
| `info=4` / `5` / `13` / `24` / `25` / `26` | 白名单满 / 非 OWNER / 已登记 / 车主拒绝 / 贴卡超时 / 屏幕确认超时；25/26 固件会自动重试 |

> **真车实测（2026-11，Model 3/Y 一代）：add-key-request 发出后，中控屏
> 不会主动显示「请刷卡」提示。** 必须先把 NFC 卡贴到中控台读卡区
> （杯托后、扶手箱前的钥匙读取器），屏幕才会弹出「是否添加新钥匙」确认框。
> 只发请求不贴卡时，车端约 30s 后会回
> `22 06 08 02 1a 02 08 19`（`FromVCSECMessage.commandStatus`：
> `operationStatus=ERROR` + `whitelistOperationInformation=25`
> `TIMED_OUT_WAITING_FOR_TAP`），这不是报文错误，而是没在窗口内贴卡。
> 官方 issue
> [#216](https://github.com/teslamotors/vehicle-command/issues/216)
> 也确认了「贴卡前没有提示」。

车端（真车）必须满足的条件：

1. **车辆必须处于唤醒状态**：人在车内、踩一脚刹车或按屏幕让中控屏亮起（官方文档原话是
   “Get in your car … have your NFC card handy”）。休眠状态下 VCSEC 不会弹刷卡提示。
2. **车辆在 P 挡**，且未开启 **代客模式 / 服务模式**。
3. **NFC 钥匙卡在手**，请求发出后 30s 内贴到中控台读卡区。
4. 车端钥匙槽未满（`info=4` 会明确返回，但部分老固件只在屏幕上提示）。
5. 同一时间只能有一个待授权的 add-key 请求，上一次请求超时后再发起。
6. `tesla-control` 本身**不能在 Windows 原生运行**（Go BLE 限制），PC 侧测试请用
   Linux/macOS/WSL；Windows 上只能用本仓库 ESP32 或模拟器。

> 连续 2 次发出仍无任何车端回包时，固件会打印
> `[PAIR] 仍未收到车端 WAIT 回包：确认车辆已唤醒、人在车内、中控屏亮起`，
> 这通常就是车端条件 1/2 未满足。

### 4.5 ESP32 屏幕上的配钥提示（不用盯串口）

固件把配钥流程做成了仪表上的一块全宽卡片（`Dashboard::buildPairCard`），
`TeslaClient::pairingHint()` 提供状态，屏幕按阶段切换：

| 屏幕内容 | 含义 / 该做什么 |
| --- | --- |
| `ADD NEW KEY` + `TAP CARD` + 倒计时秒数（橙） | 已发 add-key-request。**立刻贴卡**，倒计时是车端刷卡窗口（`CFG_TESLA_PAIR_TAP_WINDOW_MS`，30s）。贴卡后到车机确认完成前都保持这一页，不会跳到其它状态 |
| `TIMEOUT` + `RETRYING IN A FEW SECONDS`（橙） | 收到 `info=25/26` 或窗口已过；固件会自动重发，下一轮再贴卡 |
| `WINDOW CLOSED` | 当前这轮窗口用完了，等自动重发（不发请求时贴卡无效） |
| `KEY ADDED` + `PAIRED - RECONNECTING`（绿） | 配钥成功且加密握手已建立（车机确认完毕），正在取数据 |
| `FAILED` + `ERROR n`（红） | 被拒/白名单满等，`n` 对应 `info` 码，详见串口日志 |

卡片底部的 `TRY 1/3` 是本轮第几次重发；副标题会写明
`ON CONSOLE READER BY ARMREST`（读卡区位置）。

> 屏幕字体用的是 Montserrat（只有 ASCII），所以界面文案是英文；串口日志仍是中文。


---

## 5. 快速自测（无需 ESP32）

```bat
py -3 _tmp_crypto_test.py
py -3 _tmp_pair_frame_check.py
```

其中：

- `test_pairing_add_key_request()`：未配对握手 `status=1` → 明文信封 → `WAIT`
  → 刷卡 → 终态 `info=0` → 重新握手 HMAC 校验通过；
- `test_encrypted_add_key()`：OWNER 加密 `add-key` 成功；DRIVER 加钥被拒（info=5）；
- `_tmp_pair_frame_check.py`：把固件手写的 add-key-request 信封与官方 `.proto`（pb2）
  生成的字节逐字节比对，用于确认真车收到的是标准报文（应为 `IDENTICAL`，86B/前缀 `0056`）。
