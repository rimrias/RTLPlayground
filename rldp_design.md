# RTLPlayground RLDP/RLPPバックエンド設計

## 1. 結論

現行のソフトウェア式`loopdetect`を、ASIC内蔵のRLDP/RLPPへ変更することは可能である。

ただし、状態検出と遮断はASICへ移行できても、任意のCLI clearはまだ実装できない。次が未確定である。

- `0x106C` bit 2の正式な意味
- `0x1070`へ固定値4を書込む理由
- Loop状態を手動解除するASIC操作
- Recovery Time 4～255秒の正確な再開手順
- ASIC generated frameのEthernet source MAC設定経路
- `0x1084/0x1088`の実機値

フェーズ1では、RTL837xではASIC backendを既定とし、Software backendは
`loopdetect backend software`による互換経路として残す。

```text
1. Read-only RLDP status診断
2. ASIC global enable/status polling
3. Recovery 0相当、link-down clearを実装
4. CLI/Web互換性の実機確認
5. explicit clearはAdmin Disable/re-enable + readbackで実装
```

RLDP/RLPPはWeb UI上の別選択モードではない。Loop Detectionを有効にすると、RLDPが検出/probe、RLPPが防止/actionを担当する2段構成と考えられる。

## 2. 現行実装

現行実装は[rtl837x_loop.c](rtl837x_loop.c)のソフトウェア方式である。

```text
8051 timer
  -> 毎ポートから独自probe送信
  -> CPUへtrap
  -> payloadを検証
  -> 0x5310 STP stateをDisabledへ変更
```

外向きフレーム:

```text
destination MAC: 01:80:C2:00:00:0F
EtherType:       0x9000
payload:         magic, version, tx port, switch MAC, rotating token
interval:        2 sec
block:           receive port
clear:           手動
```

関連する外部インターフェース:

- `loopdetect on|off`
- `loopdetect <port> enable|disable`
- `loopdetect clear [<port>]`
- `/loop.json`
- 起動設定ファイル
- Web UI
- `loop_enabled`
- `loop_probe_ports`
- `loop_blocked_ports`
- `loop_detect_count`
- `loop_last_tx_port`
- `loop_last_rx_port`

## 3. 純正RLDP/RLPPで確認済みのレジスタ

### 3.1 Global control

```text
0x106C
```

確認済み:

- bit 0: Loop Detection時に1、Off/STP切替時に0
- bit 5: Loop Detection時に1、Off後も保持
- bit 2: 独立して読み書きされるが、役割不明
- bit 3: RTLPlayground現行コードがrandom triggerとして使用

作業仮説:

```text
bit 0 = RLDP detector/probe engine enable
bit 5 = RLPP action / block enable
bit 2 = 未確定
bit 3 = random-value trigger
```

初期化時はbit 2とreserved bitを保存し、読み書き対象以外を変更しない。

### 3.2 Loop timers

```text
0x1074
```

2個の16-bitフィールドがあり、Web UIのTime Intervalを1000倍して同じ値を書き込む。

```text
Time Interval = 2 sec
0x1074 low16  = 2000
0x1074 high16 = 2000
```

```text
0x1070
```

2個の8-bitフィールドがある。純正FWはLoop Detection設定時に両方へ固定値4を書き込む。これはWeb UIのRecover Timeではない。

初期実装では`0x1070`を値4で再現できるが、bit幅・意味が正式に確定するまでreadback検証を必須とする。

### 3.3 Loop source identifier

```text
0x1084 = 48-bit loop identifierの上位32-bit
0x1088 = 48-bit loop identifierの下位16-bit
```

スイッチMACである可能性が高い。対象純正FWでは次の値が保存されている。

```text
MAC: 1C:2A:A3:33:0B:49
0x1084 expected: 0x1C2AA333
0x1088 expected: 0x00000B49
```

ASICへ書き込む前後でreadbackし、予測値と一致することを実機試験で確認する。

### 3.4 Per-port control

```text
register address = 0x4E1C + 4 * (logical_port >> 1)
field shift      = 12 * (logical_port & 1)
field mask       = 0x00000FFF
```

再照合の結果、このアドレス生成はRTLPlaygroundの既存PVID設定と完全に一致する。
したがって`0x4E1C`はRLDPのper-port enableレジスタではない。ここへ0/1を
書き込むとVLAN PVIDを破壊するため、RLDP実装からは書込み禁止とする。

公開RTL837x register mapにより、`0x1078`がRLDP TX port maskであることを
確認した。1 bit/portで個別送信可否を表し、フェーズ1で個別enable/disableを
安全に実装できる。`0x4E1C`は引き続きPVID registerであり使用禁止。

### 3.5 Runtime status

```text
0x1090
```

Loop状態bitmapとして読み取る。

```text
0x1090 bit n = 0 -> normal
0x1090 bit n = 1 -> loop/blocked
```

純正FWからCPUによる直接write経路は確認できていない。Loop解除はASIC内部または別レジスタ経由と考えられる。

### 3.6 Recovery

Recovery TimeはASIC `0x1070`ではなく、純正FWのソフトウェア状態にある。

```text
0秒:     時間経過による再試行なし
4～255秒: 期限後に再試行
```

Recover Time後にポートを戻すと、物理ループが残っていれば短時間ARP/DHCPv6ストームが発生することを実測した。

安全上、ASICバックエンドではRecovery Timeを0だけ受理し、時間経過による
自動再開を実装しない。Software backendでは4～255秒の自動clearをUI/CLIから
設定できるが、物理ループが残る場合の再遮断窓は利用者が理解する必要がある。

Time IntervalはSoftware backendで1～32767秒、ASIC backendでは
16-bit millisecond fieldの制約により1～65秒を受理する。設定は起動configへ
保存され、`loop.json`の`interval`/`recovery`としてWeb UIへ返す。

## 4. 互換性判断

### 4.1 置換可能

次は既存インターフェースを維持したまま置換できる。

- 全体on/off
- ポート単位enable/disable
- 有効・無効状態の表示
- blocked状態の表示
- link状態の表示
- detect count
- 起動時の設定再生
- 2秒周期設定
- link-down/re-linkupによるLoop状態解除
- Admin DisableによるLoop状態解除

### 4.2 条件付きで置換可能

次は追加処理または表示変更が必要である。

| 項目 | 対応 |
| --- | --- |
| `loop_detect_count` | `0x1090`の0→1遷移だけ増加させる |
| `lastTx` | ASIC内部送信のため通常状態で取得不可。`-1`または`unknown`へ変更 |
| `lastRx` | blocked bitmapから受信側ポートを取得できる場合のみ記録 |
| `loop_blocked_ports` | `0x1090`をポーリングして更新 |
| STP連携 | STP stateの書換えは初期段階では行わず、ASIC RLPPを優先 |
| Web refresh | `/loop.json`のポーリング間隔内で状態更新 |

### 4.3 現段階で未実装

次は完全な解除手段を確認するまで実装しない。

- `loopdetect clear`をASIC bitmap直接操作として実装すること
- `loopdetect clear <port>`をASIC bitmap直接操作として実装すること
- Recovery Time 4～255秒
- `0x1070`の変更
- `0x106C` bit 2の変更
- 既存blockを保持したOFFからの状態復元

既存のclearコマンドを成功形に見せてはいけない。ASIC backendでは、明示的なclear操作はエラーまたは`not supported`を返し、link-downまたはAdmin Disableを利用するよう案内する。

## 5. 推奨アーキテクチャ

`rtl837x_loop.c`を直接置き換えず、共通APIを維持した二重バックエンド構成とする。

```c
enum loop_backend {
    LOOP_BACKEND_SOFTWARE,
    LOOP_BACKEND_ASIC_RLDP
};
```

RTL837xでの初期値は`LOOP_BACKEND_ASIC_RLDP`とする。非対応machineでは
`LOOP_BACKEND_SOFTWARE`を使う。保存設定`loopdetect backend software|asic`
で、inactiveかつblockedでない状態に限り切り替える。

### 共通API

既存APIを維持する。

```c
void loop_init(void);
void loop_tick(void);
bool loop_set_port(uint8_t port, bool enabled);
bool loop_set_enabled(bool enabled);
bool loop_clear_port(uint8_t port);
bool loop_clear_all(void);
```

ASICバックエンド固有関数:

```c
bool loop_set_backend(enum loop_backend backend);
bool loop_asic_available(void);
```

初期版では`rldp_clear_port()`を公開しない。解除可能な安全な経路を確認するまで、clearは共通dispatcherがSoftwareかASICかを見て処理する。

### バックエンド動作

#### Software

- 現行のprobe生成
- CPU trap
- token validation
- `0x5310`へBlockingを反映
- manual clear

#### ASIC RLDP/RLPP

- probe生成・検出をASICへ移譲
- ソフトウェアprobe/FDB trapを停止
- `0x1090`をポーリング
- 0→1 transitionを検出イベントとして記録
- current blocked bitmapを`loop_blocked_ports`へ反映
- `0x1078`のTX port maskに基づき個別ポートを対象化する

### 状態ポーリング

```text
old_status = 0

loop_tick():
    status = read 0x1090
    new_bits = status & ~old_status
    loop_detect_count += population_count(new_bits)
    loop_blocked_ports = status
    old_status = status
```


8051にpopcountを重く実装せず、最初のバージョンでは最大ポート数分のbit確認を行う。

`lastRx`はnew bitのうち最初に見つかったポートとし、`lastTx`はASIC送信ポートを取得できないため`0xff`を維持する。

### ASIC backend状態機械

```text
DISABLED
  on
    -> ACTIVE

ACTIVE
  0x1090 transition 0->1
    -> BLOCKED
  off
    -> DISABLED

BLOCKED
  link-down / Admin Disable
    -> 0x1090再評価
    -> ACTIVE
  off
    -> DISABLED_BLOCK_PRESERVED

DISABLED_BLOCK_PRESERVED
  on
    -> ACTIVE（既存0x1090を再読込）
  link-down / Admin Disable
    -> ACTIVEまたはDISABLED
```

`DISABLED_BLOCK_PRESERVED`はbit 5が保持され、bit 0だけOffになる純正挙動に対応する。API上の`blocked`は`loop_enabled`ではなく、必ず`0x1090`から表示する。

### clear dispatcher

```text
Software backend:
  clear all/port -> stp_loop_block(..., false)

ASIC backend:
  clear all/port -> PHY Admin Disable
                 -> 0x1090 readback
                 -> PHY Admin Enable
```

ASIC clearは、実際に`0x1090`がclearされたreadback確認ができた場合だけ成功を返す。
clear前後でspeed/autonegotiation registerは変更しない。PHY MMD31
`0xA610`のAdmin bitだけをdisable→enableする。

## 6. レジスタ操作

### Enable

推奨順序:

```text
1. 0x106Cをreadback
2. 0x1084/0x1088へswitch MACを書込む
3. 0x1074へinterval msをlow/high両方に書込む
4. 0x1070へ既定またはreadback済み値を書込む
5. 0x106C bit 5をset
6. 0x106C bit 0をset
7. 0x106Cをreadbackして検証
```

bit 5を先に有効化することで、probe engine起動前に遮断actionを準備する。

### Disable

```text
1. 0x106C bit 0をclear
2. bit 5、bit 2、reserved bitを保持
3. 0x1090の状態を読み続ける
```

これは純正FWの既存block保持動作と一致する。

### Port enable

```text
reg  = 0x1078
mask = PORT_BIT(port)
```

enableは対象bitをset、disableはclearする。readbackで対象bitが要求値と
一致する場合だけ成功を返す。

### Status

```text
status = REG_READ(0x1090)
blocked = status & PORT_BIT(port)
```

### MAC

```text
REG_SET(0x1084, mac[0..3])
REG_SET(0x1088, (existing & 0xffff0000) | mac[4..5])
```

上位16-bitをread-modify-writeで保存する。

## 7. Clearと解除の扱い

ASIC backendでは、解除方法を2種類に分ける。

```text
自然解除:
  - physical link-down
  - admin port Disableによるlink-down

任意解除:
  - loopdetect clear
  - loopdetect clear <port>
```

自然解除は実機で確認済みである。フェーズ2では、任意clearを確認済みの
Admin Disableによるlink-downイベントへ変換する。これはloop-group単位の解除であり、
同一loopの複数`0x1090` bitがclearされることを許容する。

内部状態だけを0にする実装は禁止する。ASICがblockedを保持している状態でUIだけnormalにすると危険である。

### 7.1 実機確認: リンクダウン時のクリア

Loop Detection、Recovery Time 0秒でポート3と4を物理ループした場合:

```text
検出後:
  port3 = Loop/blocked
  port4 = Loop/blocked
```

その後、ポート3のLANケーブルだけを抜いた状態では:

```text
port3 = Down
port4 = normal link-up / Loop表示なし
```

ここから次が確認できた。

1. Recovery Time 0でも、リンクダウンによりLoop状態は解除される。
2. ポート3だけのリンクダウンで、既にLoop状態だったポート4も解除される。
3. 解除は対象ポート単独ではなく、ループ組に属するポート群またはハードウェアのloop detection status全体を再評価する。
4. `0x1090`をCPUから直接クリアしなくても、ASICリンク状態変更によってLoop bitmapが更新される。

したがって、正常なクリア経路の1つは:

```text
Loop detect
  -> 0x1090にport3/port4を反映
  -> port3 link-down
  -> ASICがLoop条件を再評価
  -> 0x1090のport3/port4 bitをclear
  -> port4 forwardingへ復帰
```

初期ASICバックエンドでは、このlink-down経路を標準の解除方法として扱う。`0x1090`への直接writeは不要で、推奨しない。

### 7.2 再接続時の注意

回復後に同じポート間のループを再接続すると、再検出まで一般転送が開始され、ARP/DHCPv6ストームが発生し得る。Link-downによるclearは機能上の復旧だが、安全に「ループが消えた」ことを証明するものではない。

リンク変化処理では次を推奨する。

1. Link-downを検出したらLoop状態をreadback
2. Link-up直後に`0x1090`をポーリング
3. 可能なら新規RLDP probeを即時送信
4. 再検出前の一般トラフィック窓をStorm Controlで抑制

### 7.2.1 管理Disableによるクリア

Port3/4ループ中に、Port3の管理Stateを`Disable`へ変更したところ:

```text
port3 = Disable / 10M / link down
port4 = Enable / Loop表示なし
```

これは物理ケーブルを抜いた場合と同じ結果である。Port3の管理Disableもリンクダウン相当としてASIC Loop bitmapを再評価し、Port4のLoop bitを含めて解除する。

したがって、Loop解除トリガーは次の状態変化である。

```text
物理リンクダウン
  または
管理ポートDisableによるリンクダウン
    ↓
ASIC loop-condition再評価
    ↓
0x1090 Loop bitmap clear
```

ここでの`Disable`は、Loop Detection画面のportEnableではなく、一般Port SettingのAdmin state変更である。RLDP per-port fieldを0にする操作と、ポートそのものをDisableする操作は別物である。

実装上:

- RLDP port disableは送信/検出対象設定の変更
- Admin port disableは物理link-down
- 両者を同じclear操作として扱わない

`loopdetect <port> disable`だけで自動clearするとは限らず、Admin Disableによるクリアは確認済みである。

### 7.3 clear API方針

clearの正式レジスタwriteは未確認だが、link-down経路は確認済みである。

したがって:

- ASIC backendでは`loopdetect clear [<port>]`は実際の解除確認なしに成功にしない
- Re-probe/reinitializeをclear相当として実装する場合は、`0x1090`の実際のclearをreadbackして成功判定する
- `link-down -> 0x1090 clear`を標準状態遷移として扱う
- software backendの手動clearは従来どおり維持する
- `loopdetect` on/offはsoftware backendと同じコマンド形を維持する

## 7.4 任意ポートclearに必要な情報

`clear <port>`を実装するには、「全Loop状態を解除する」だけでは不十分で、指定ポートの`0x1090` bitだけを0にする操作を特定する必要がある。

### 必須情報

#### 1. 対象bitの位置

次を実機で確認する。

```text
physical port 3 -> logical port ?
physical port 4 -> logical port ?
0x1090 bit n    -> physical port n ?
```

UIの表示だけでは物理番号と論理番号の一致を証明できない。実機で単一ポートだけをLoop状態にして、`0x1090`がどのbitになるかを確認する。

#### 2. clear後のreadback条件

任意ポートclearは、操作後に次を満たす必要がある。

```text
clear前:
  0x1090 & PORT_BIT(target) != 0

clear後:
  0x1090 & PORT_BIT(target) == 0
  0x1090の他ポートbit == clear前と同じ
```

これを満たさない操作はclearとして扱えない。

#### 3. 解除を行うASIC入力

次の候補を一つずつ試し、対象bitだけが変化するものを探す。

| 候補 | 操作 | 必要な確認 |
|---|---|---|
| `0x1090` | bit clear / value write | W1Cかread-onlyか |
| `0x106C` bit 5 | 1→0→1 | 全Loop状態が解除されるだけか |
| per-port link state | Disable→Enable | 対象ポートだけ解除できるか |
| STP/MSTP state | forwarding state toggle | 解除または表示だけか |

#### 4. 解除単位

次のどちらかを確定する。

```text
type A: per-port clear
  target port bitだけ0になる

type B: loop-group clear
  同一ループに属する複数port bitが0になる
```

現時点で確認済みのlink-downはtype Bの可能性が高い。任意ポートclearはtype Aを必要とする。

### 推奨する実験

#### 準備

1. Recovery Timeを0へ設定
2. Loop対象をport3/4へ限定
3. Port3/4間だけをループ
4. `0x1090`、`0x106C`、`0x1070`、`0x1074`、`0x5310`を記録

#### 手順

```text
1. target=port3とする
2. 操作候補を1つだけ実行
3. 0x1090を即時読み戻す
4. 100ms後、1秒後、2秒後にも読み戻す
5. port3とport4の表示・リンク・通信を記録
```

同じ試験を`target=port4`でも行う。

#### 操作候補の優先順

```text
1. global bit5を1→0→1
2. global bit0を1→0→1
3. 0x1090対象bit write-clear
4. 正体を確定したper-port ASIC registerだけを候補として試験
```

危険性が高いため、次は最後に試す。

- `0x1090`へ全値0を書込む
- `0x106C`全体を0へ書込む
- reserved bitを含めた書込み
- 未確定registerのreserved fieldを変更

### 成功条件

以下をすべて満たす操作だけをclear候補とする。

1. `0x1090`のtarget bitが0になる
2. 他のblocked bitが不変
3. 対象ポートのリンクが維持される
4. 物理ループを残したまま再検出可能
5. clear直後だけでなく次のprobe周期後も状態が確認できる
6. 再起動前後で意味が再現される
7. STP状態や他ポートの転送状態を破壊しない

### 追加で必要な逆アセンブル

次をGhidraで追跡する。

- `0x1090` read直後のLoop解除分岐
- Loop port stateの1→0遷移
- link interrupt handler
- Recovery timer expiry
- `0x1090`への間接write
- `0x5310`との同期

### 実装判定

```text
per-port target bit clearが確認できる:
  -> loopdetect clear <port>実装可能

loop-group clearしか確認できない:
  -> loopdetect clear <port>は対象PHYをlink-downさせ、loop-group解除をreadbackする

link-down/recovery以外で解除不可:
  -> clear失敗を返し、port Admin stateは必ず復元する
```

## 8. Recoveryの扱い

ASIC backend初期版では次を選ぶ。

```text
Recovery Time = 0相当
```

実機で確認済み:

- 36秒以上自動再開しない
- リンクダウン/re-linkupで解除される可能性

4～255秒の自動Recoveryは次が判明してから実装する。

- 開始トリガー
- blocked portごとのtimer
- 再開レジスタ操作
- `0x1090`の再検出までの遅延
- Storm Controlとの相互作用

## 9. STPとの関係

純正Web UIではLoop DetectionとSpanning Treeを同じLoop functionで切り替える。

RTLPlaygroundではSTPを独立設定としているため、ハードウェアRLDPと同時有効化を明示的に検証する必要がある。

初期方針:

1. STPとASIC RLDP/RLPPの同時有効化を禁止する
2. STPを有効化する場合、RLDP/RLPPを停止する
3. mutual exclusionの解除は実機互換性確認後

理由:

- 両方式ともポート遮断状態を扱う
- `0x5310`のポートstateとASIC RLPPの関係が未確認
- STPのstate遷移でhardware blockを解除する可能性がある

## 10. Web UI/API設計

既存JSON shapeを維持する。

```text
on
count
lastTx
lastRx
ports[].probe
ports[].blocked
ports[].link
```

ASICバックエンドでは:

```text
on       = bit 0 state
blocked  = 0x1090 bit
probe    = ASIC backendでは全user portが対象
lastTx   = -1
lastRx   = newly blocked port
```

`on`表示にbit 5も含めない。bit 0がdetect/probe engineの状態を表す。

## 11. 実装ファイル

想定変更:

```text
rtl837x_loop.h
  backend選択
  公開状態は維持
  ASIC固有APIを追加

rtl837x_loop.c
  backend dispatch
  status polling
  software codeの分離

rtl837x_regs.h
  0x106C
  0x1070
  0x1074
  0x1084
  0x1088
  0x1090
  bit/mask定義

rtl837x_port.c
  変更不要（0x4E1C PVIDとの衝突を避ける）

cmd_parser.c
  backend切替が必要な場合のみ新コマンド
  clear失敗を明示

httpd/page_impl.c
  既存JSONを維持しつつbackendを追加

test/test_loop.c
  software regression
  ASIC status transition tests

doc/loop-detection.md
  hardware/software backendの違い
```

## 12. テスト計画

### 実装フェーズ

| Phase | 内容 | clear | 既定backend |
|---|---|---|---|
| A | Read-only status、global control、reg diagnostic | 既存Software | Software |
| B | RTL8372/RTL8373 ASIC RLDP/RLPP、Recovery 0、100ms polling | unsupported | ASIC |
| C | link-down/Admin DisableとWeb/APIの実機受入 | unsupported | ASIC |
| D | Admin link bounceによる任意clear | 対応 | ASIC |
| E | clear開放後の回帰・実機受入 | 対応 | ASIC |

### Unit tests

- PVID `0x4E1C`をRLDPが変更しない
- `0x1090` 0→1検出
- 連続Loop状態を重複countしない
- 1→0 transition
- software backend regression
- STP mutual exclusion
- readback失敗を成功扱いしないこと

### Host-side hardware simulation

- global register
- source MAC register
- status bitmap
- command/API JSON

### 実機試験

1. Loop Detection OFFのレジスタreadback
2. ON時の`0x106C/1070/1074/1084/1088`
3. PVID `0x4E1C`がLoop操作で変化しないこと
4. Loop前の`0x1090=0`
5. ポート3/4ループ後のbitmap
6. Web UI表示との一致
7. リンクダウン/re-linkup後のbitmap
8. Recovery 0で36秒以上再開しないこと
9. OFF後もblocked stateが保持されること
10. clear方法の実験
11. STP切替時の安全性

## 13. 受入条件

ASICバックエンドを既定にする条件:

- `0x106C` enable/disableの挙動が再現できる
- `0x1074` intervalがreadback一致する
- `0x1084/1088` source IDがMACと一致する
- ASIC backendで`0x1078` TX port maskを個別変更できる
- `0x1090` stateがWeb UIと一致する
- OFF後のblock保持を再現できる
- port3/4 loop後にport3 link-downで両ポートのLoop bitが解除される
- port3 Admin Disableでも両ポートのLoop bitが解除される
- clearまたは明示的な失敗動作があり、成功時はreadback済み
- link-down/re-linkupの状態遷移を記録できる
- ARP/DHCPv6ストーム再発時間が許容される
- software backendの既存テストがすべて通る
- 新規ASIC backend testが通る
- RTL8372で`0x8899` probeが送信される
- Port3/4 loop時に`0x1090`の2bitをAPIがblockedとして表示する
- 0→1 transitionごとだけdetect countが増える
- 同じEthernet loop条件でARP/DHCPv6 stormを発生させない

### 13.1 フェーズ1実機確認結果

RTL8372NのHC-SWTG124ASで以下を確認した。

- `/loop.json`が`backend:"asic"`を返す
- Software `0x9000` probeが消え、ASIC `0x8899` probeが2秒周期で送信される
- ループなしではPort1–6すべて`blocked:false`
- Port3–4 loopでPort3/4だけ`blocked:true`かつ`link:true`
- detect countが2→4へ増加し、stable blocked bitmapでは再countしない
- `lastTx:-1`、`lastRx:4`がASIC情報の制約どおり表示される
- 6.7秒のblocked観測でARP/IPv6 stormは発生しない

追加のTime Interval受入試験:

- Web UIで4秒へ設定
- `/loop.json`が`interval:4`, `intervalMax:65`, `recovery:0`を返す
- ASIC `0x8899` probeの実測間隔が4.000501秒
- 旧Software `0x9000` probeは観測されない

未解決事項はASIC generated frameのEthernet source MACである。switch MAC
`1C:2A:A3:1A:78:E2`に対してcapture上は`00:E0:4C:00:00:00`となった。
`0x1084/0x1088`のloop identifierはペイロードへ反映され、block動作自体は
成立しているが、source MAC用の別registerはフェーズ2で追跡する。

## 14. 最終判断

現行`loopdetect`をRLDP/RLPPへ変更することは、静的解析上は可能である。特に次の基盤は十分に特定できた。

```text
global enable
  0x106C bit0, bit5

interval
  0x1074

source ID
  0x1084 / 0x1088

per-port enable
  未確定。PVID 0x4E1Cは使用禁止

runtime status
  0x1090
```

リンクダウンおよびAdmin Disableによる解除は実機で確認できた。一方、
ユーザーコマンドによる任意clearはPHY Admin Disable/re-enable + 0x1090
readbackで実装した。Recovery 4～255秒のASIC再開手順は未確定である。

フェーズ1の実装方針は:

- RTL8373ではASIC backendを既定として使用
- `0x1078`によるper-port enable/disableとstatus pollingを実装
- Software backendを明示切替の互換経路として維持
- Recovery 0のみ実装
- link-down/Admin Disableを標準解除経路として扱う
- clear commandはASIC backendでAdmin Disable/re-enable + `0x1090` readbackを使用
- source MAC設定経路、Recovery再開、bit 2はフェーズ2で確認

`0x4E1C`をRLDPのper-port controlとして扱う前解析は誤りだった。これはPVID
registerであり、VLAN設定を破壊するためフェーズ1実装から完全に除外した。
