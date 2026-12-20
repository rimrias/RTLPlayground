# 純正ファームウェアのループ防止機能解析方針

## 1. 目的

`original-HORACO_HC_SWTG124AS.bin` を解析し、Realtek独自のループ防止機能について次を特定する。

- RLDPとRLPPに相当する動作モード
- プローブフレームの送受信方法
- ASICレジスタとソフトウェア処理の役割
- ポート検出、遮断、回復の状態遷移
- Web UI、設定保存、再起動時復元の処理
- RTLPlaygroundへ移植可能な部分と、ASIC非公開仕様に依存する部分

この文書は、静的解析で確認できた事実と、今後の実機観測で確認すべき仮説を分けて記録する。

## 2. 対象ファームウェア

対象は次の2 MiBバイナリである。

```text
original-HORACO_HC_SWTG124AS.bin
サイズ: 2097152 bytes
先頭16 bytes: 00 40 02 0c e7 ef c3 60 01 d3 92 00 22 02 0e 40
```

先頭2バイト `00 40` は、起動時にプリフェッチされるBANK0領域のサイズ `0x4000` を示す。これは既存の [doc/ghidra.md](doc/ghidra.md) の説明と一致する。


## 3. 静的解析で確認できた事項

### 3.1 ループ設定画面

ファームウェア内には次の文字列が存在する。

- `Loop protocol Setting`
- `Loop function`
- `Loop Detection`
- `Loop Prevention`
- `Spanning Tree`
- `Time Interval`
- `Recover Time`
- `Loop State`
- `Loop Status`

ループ機能の選択肢は、HTML上では次の値で表される。

| 値 | 表示候補 | 確度 |
| ---: | --- | --- |
| 0 | OFF | 高い |
| 1 | Loop Detection | 高い |
| 3 | Spanning Tree | 高い |

`2` を使用する箇所は現時点で確認できていない。

### 3.2 設定項目

純正Web UIには次のフォーム値がある。

| フォーム名 | 入力範囲 | 用途 |
| --- | --- | --- |
| `func_type` | 0, 1, 3 | OFF / Loop Detection / Spanning Tree |
| `interval_time` | 1～32767 | 送信または検出間隔 |
| `recover_time` | 0、または4～255 | 遮断ポートの回復時間 |
| `portid` | 複数選択 | 対象ポート |
| `portEnable` | 0または1 | ポート単位の有効化 |

設定処理のエンドポイントは次のとおりである。

```text
POST /loop.cgi
  cmd=loop
  func_type=...
  interval_time=...
  recover_time=...

POST /loop_port.cgi
  cmd=rlp
  portid=...
  portEnable=...
```

### 3.3 状態表示

ループ関連の状態表示には次の文字列がある。

- `Disabled`
- `Blocking`
- `Listening`
- `Forwarding`

これらが物理ポート単位の状態なのか、RLDP/RLPP固有の状態なのかは、まだ確定していない。STP状態と同名のため、文字列を状態表示として流用している可能性も考慮する。

### 3.4 RLDP/RLPPに関する兆候

純正FWには次の画像リソース名がある。

- `/RJ45_loop_rldp_up.png`
- `/RJ45_loop_rlpp_up.png`
- `/Fiber_loop_rldp_up.png`
- `/Fiber_loop_rlpp_up.png`

また、現行コードには次のRLDP関連レジスタ名がある。

| レジスタ | アドレス | 現在の用途 |
| --- | ---: | --- |
| `RTL8373_RLDP_TIMER` | `0x1074` | RLDPタイマー候補 |
| `RTL837X_RLDP_RLPP` | `0x106C` | RLDP/RLPP制御および乱数生成候補 |
| `RTL837X_RAND_NUM0` | `0x107C` | 乱数 |
| `RTL837X_RAND_NUM1` | `0x1080` | 乱数 |
| `RTL837X_REG_LED_RLDP_1` | `0x65F8` | RLDP LED制御 |
| `RTL837X_REG_LED_RLDP_2` | `0x65FC` | ポート別RLDP LED割り当て |
| `RTL837X_REG_LED_RLDP_3` | `0x6600` | ポート8用RLDP LED割り当て |

`Loop Prevention Setting` は画面タイトル、`Loop Prevention` は表示文言として存在するが、現在のモデルのLoop function選択肢には現れない。実際の選択肢は `Off`、`Loop Detection`、`Spanning Tree` であり、Loop Prevention modeが強制選択される証拠はない。

`RLDP`はLoop Detectionで使用される可能性が高い。一方、`RLPP`がLoop Preventionの独立した選択モードであるとする以前の推定は否定される。`RLPP`は同一画面の内部処理名、ASICのサブ機構、またはポート状態表示用名称の可能性が残る。

### 3.5 設定復元

純正FWには次の初期化関数名と思われる文字列がある。

```text
sal_loop_config_restore()
```

起動時にループ設定を復元する処理が存在する可能性が高い。保存領域の構造、オフセット、チェックサムは別途特定する。

### 3.5.1 レジスタ整理表

以下はアドレスごとの現時点の整理である。「純正FW確認済み」と「RTLPlaygroundでの名称・推定」を分ける。

| アドレス | 分類 | 純正FWで確認した事実 | 役割の確度 | 備考 |
| ---: | --- | --- | --- | --- |
| `0x106C` | ASIC | bit 0、bit 5、bit 2を個別にread-modify-writeする | 確定: RLDP/RLPP系制御レジスタ | bit 3はRTLPlaygroundがハードウェア乱数要求に使用。各bitの正式名は未確定 |
| `0x1070` | ASIC | 2個の8-bitフィールドをread/writeする。Loop Detection処理で両方へ固定値4を書込む | 確定: ASIC内部8-bit設定 | Recovery Timeそのものではない。しきい値・状態遷移・RLDP/RLPP補助値候補 |
| `0x1074` | ASIC | low/highの各16-bitへ同じ値を書込む。値はUI秒数×1000 | 高確度: Loop Interval（ms） | Time Interval 2秒では両16-bit欄へ2000を書込む |
| `0x107C` | ASIC | 32-bit値を読み取る経路がある | 確定: 乱数レジスタ | RTLPlaygroundでは乱数値の一部として使用 |
| `0x1080` | ASIC | 現在のRTLPlayground実装名称として存在 | 未確認 | 純正FWでの直接ASIC参照を再確認できていない。`0x107C`のみ直接read wrapperを確認 |
| `0x1084` | ASIC | 48-bit値の先頭4バイトを32-bitとして書込む | 高確度: Loop source ID高位4バイト | スイッチMACの`1C:2A:A3:33`候補。per-port設定ではない |
| `0x1088` | ASIC | 同じ48-bit値の残り2バイトを下位16-bitへ書込む | 高確度: Loop source ID下位2バイト | スイッチMACの`0B:49`候補。上位16-bitは今回の経路では更新しない |
| `0x1090` | ASIC | Loop Detection表示経路で読取り、ポートbitとのANDでLoop状態を判定する | 高確度: Loop-blocked port bitmap | 現在はread-only経路のみ確認。下位16-bitで対象ポートを表す可能性 |
| `0x4E1C + 4*(n >> 1)` | ASIC | 2ポートを1ワードに格納。偶数/奇数ポートを12-bitずつread-modify-writeする | 確定: PVID | RLDP controlではない。書換えはVLAN設定を破壊する |
| `0x4ECC` | ASIC | 純正FWのRLDP設定関数とは別経路 | RTLPlayground名称あり: RMA0 | `port_rldp_on()`試験関数が0へ設定するが、現在未使用 |
| `0x4F1C` | ASIC | 純正FWのRLDP設定関数とは別経路 | RTLPlayground名称あり: RMA | `port_rldp_on()`試験関数が0へ設定するが、現在未使用 |
| `0x5310` | ASIC | 純正RLDP設定getter/setterで直接参照していないことを確認 | 既存実装で確認: STPポート状態 | ポートごと2-bit: 00 Disabled、01 Blocking/Discarding、10 Learning、11 Forwarding |
| `0x5F34` | ASIC | 未確認 | 既存実装で確認: link change interrupt mask候補 | リンクダウンイベント処理に関係 |
| `0x5F84` | ASIC | 未確認 | 既存実装で確認: switch interrupt mode | 純正FWと同じ値か未確認 |
| `0x5F88` | ASIC | 未確認 | 既存実装で確認: link change interrupt status | link-down時のLoop解除経路候補 |
| `0x65F8` | ASIC | 純正FW設定getter/setterの直接対象ではない | 既存実装で確認: RLDP LED control | LED表示に使用される候補 |
| `0x65FC` | ASIC | 純正FW設定getter/setterの直接対象ではない | 既存実装で確認: port RLDP LED mapping | ポート別LED割り当て候補 |
| `0x6600` | ASIC | 純正FW設定getter/setterの直接対象ではない | 既存実装で確認: port 8 RLDP LED mapping | 高位ポートLED候補 |
| `0x6724` | ASIC | 純正FW確認中 | 既存実装で確認: CPU trap port control | STP/BPDU、reserved multicastのCPU転送先 |

#### レジスタbitの現状

`0x106C`の構造体対応は次である。

```text
bit 0  ← loop_config.offset 0
bit 5  ← loop_config.offset 1
bit 2  ← loop_config.offset 8
bit 3  ← RTLPlayground上のrandom trigger
```

bit 0はLoop Detectionモード時に有効化しOffまたはSTP切替時に解除するため、detector/probe側のenableである。bit 5はOff後も保持され、STP切替でも別経路でSTPを起動するため、STPではなく既存遮断/action側のenableと解釈するのが自然である。bit 2だけは正式な役割が残る。

Loop Detection有効化時はbit 0とbit 5を同時に1へする。Off時はbit 0だけを0へし、bit 5とbit 2を保持する。したがって、現時点では次を作業仮説とする。

```text
bit 0 = detector / probe engine enable
bit 5 = prevention / port-block action enable
bit 2 = 未確定の補助enable
```

Offでもbit 5を保持するため、bit 0は新たな検出を止め、bit 5は既存の防止/遮断状態を維持する可能性が高い。Spanning Tree選択時もbit 5を残し、STPは別の処理で起動するため、bit 5はSTP enableではない。

作業上の確定度:

```text
bit 0: 高確度でRLDP detection/probe enable
bit 5: 高確度でRLPP action / port-block action enable
bit 2: 未確定
bit 3: RTLPlayground実装上、random-value trigger
```

#### タイマー配置

確認できたのは「2組のフィールド」であり、A/Bの正式な意味は未確定である。

```text
0x1070: 8-bit  A, 8-bit  B
0x1074: 16-bit A, 16-bit B
```

UIの入力範囲と照合すると、A/Bの各組が次の形である可能性が高い。

```text
16-bit interval
 8-bit hardware internal value
```

一組をRLDP用、もう一組をRLPP用とする可能性が高い。Loop Detection有効化時はUI Time Intervalを両方の16-bit欄へ同じ値で書く。

```text
UI Time Interval = 2 sec
  -> 2 * 1000
  -> 0x1074 low16  = 2000
  -> 0x1074 high16 = 2000
```

ただし、`0x1070`へは固定値4を両方の8-bit欄へ書く。

```text
0x1070 low8  = 4
0x1070 high8 = 4
```

画像でRecovery Time=10を指定していても、このコードパスでは4になるため、固定値4をUI Recovery Timeとして扱ってはいけない。

`0x1070=4`は、loop intervalの補助値、検出連続回数、状態遷移guard、またはRLDP/RLPPそれぞれの内部しきい値候補である。

静的解析で確定できたのは、`4`が`0x1070`の2つの8-bit欄へ個別に書かれることだけである。`Time Interval`とは別に固定され、Recovery Timeからも計算されないため、実機で`0x1070`だけを変更して効果を測定しない限り、これ以上の名前付けは安全でない。

#### Loop identifierとper-port設定の配置

以前は`0x1084/0x1088`を6ポート分の設定と推定したが、呼び出し側で48-bit値をまとめて処理するため、この推定は撤回する。

```text
48-bit loop identifier
  -> 0x1084: 上位32-bit
  -> 0x1088: 下位16-bit
```

最も有力な候補はスイッチMACアドレスである。これは外向きRLDP候補フレームの送信元MACと、ループ検出時の「自分のプローブ」識別に必要な48-bit識別子という性質と一致する。

キャプチャした送信元MAC `1C:2A:A3:33:0B:49` は、純正FWイメージ末尾の保存領域 `0x1FC000` にそのまま存在する。

```text
flash 0x1FC000: 1C 2A A3 33 0B 49

予測されるASIC値:
  0x1084 = 0x1C2AA333
  0x1088 low16 = 0x0B49
```

実機のレジスタダンプがまだないため値としては未確認だが、48-bit値の構造と保存MAC・フレーム送信元MACの一致から、`0x1084/1088`がスイッチMACである確度は高い。

当初の解析では`0x4E1C`をper-port RLDP設定としたが、実装との再照合で
既存PVID registerと完全一致したため、この同定は誤りと判断した。
ASICのper-port RLDP selectorは後続解析で`0x1078`と確定した。

```text
logical port 0:  bits [11:0]
logical port 1:  bits [23:12]
logical port 2:  次レジスタ bits [11:0]
logical port 3:  次レジスタ bits [23:12]
```

Web UIの`portid`と`portEnable`処理から、この12-bitフィールドをRMWする経路を確認した。UIから渡される値は`0`または`1`で、12-bitフィールド全体をその値へ置換する。したがって現行Web UIの意味は次で確定できる。

```text
portEnable = 0 -> 12-bit field = 0x000
portEnable = 1 -> 12-bit field = 0x001
```

上位11-bitは現行UIで常に0へなる。現行Web UIから変更可能なのはbit 0だけであり、上位bitはreservedまたは他処理専用である。

#### Loop Detection設定例

以下は、観測したUI設定から予測するレジスタ状態である。

```text
Loop function = Loop Detection
Time Interval = 2 sec
Recover Time  = 10 sec
```

```text
0x106C:
  bit 0 = 1
  bit 5 = 1
  bit 2 = 既存値
  bit 3 = random trigger時だけ一時的に使用

0x1074:
  low16  = 0x07D0  (2000 ms)
  high16 = 0x07D0  (2000 ms)

0x1070:
  low8  = 0x04
  high8 = 0x04

0x1084/1088:
  = switch MAC / loop identifier

0x1090:
  Loop検出前 = 0
  Loop検出後 = port bitが1

XDATA 0x1871:
  = 10
```

Recover TimeはASICレジスタではなく`0x1871`のソフトウェア設定であるため、この例で`0x1070`は`4`のままである。

#### Loop状態レジスタ

`0x1090`は設定とは別に、現在Loop状態になっているポートを読む。

```text
read 0x1090
  -> 1 << port
  -> AND
  -> 0: normal
  -> 非0: Loop/blocked
```

表示経路はlogical port numberをそのままbit位置へ使う。これまでの画像でポート3/4がLoop表示だった場合、`0x1090`は論理ポート配置が物理ポートと一致すれば`(1<<3)|(1<<4)`に相当する値を持つ。

Web UIの赤色表示やLED状態は、この読み出し結果を使う可能性が高い。設定、識別子、実行状態は次のように分離される。

```text
0x1084/1088: 48-bit switch/loop identifier
0x1090:      runtime blocked/loop bitmap
```

純正FW内で`0x1090`へ直接書込む経路は今回確認できなかった。したがって、Loop検出、Recovery、リンクダウンに応じたbitmap更新はASIC内部または別レジスタ経由で行われる可能性が高い。

bit値と表示状態の対応も次のとおり確認した。

```text
0x1090 bit n = 0 -> non-loop
0x1090 bit n = 1 -> loop/blocked
```

#### Recovery Timeの実体

UIのRecovery Timeは、ASIC `0x1070`ではなく、8051 XDATA側で管理される可能性が高い。

```text
XDATA 0x1871 = recovery_time
```

逆アセンブルでは、次の検証条件を確認した。

```text
recovery_time == 0  : 許可
recovery_time >= 4  : 許可
recovery_time 1..3  : エラー
```

これはWeb UIの `(0 or 4～255)` と一致する。Recover Time=10後の再開・再検出・再遮断も、このソフトウェアタイマーで説明できる。

したがって質問の「4はRecovery Timeの4か」に対する答えは、**形式上は同じ4だが、今回のASIC書込みの4はUIで指定した10秒ではないため、同一視できない**、が現時点の結論である。

#### 実際に確認済みの設定経路

```text
getter 0x2CAB
  -> BANK9 CODE:841E
  -> 0x106C / 0x1084 / 0x1088 / 0x1070 / 0x1074 を読取
  -> XDATA loop_config 構造体へ格納

setter 0x2CA5
  -> BANK9 CODE:819D
  -> loop_config を検証
  -> 上記ASICレジスタへ書込み
```

このgetter/setterが確認したのは、各レジスタがLoop設定構造体と対応するという点である。各bitにRLDP/RLPP等の正式名称を付けるには、Loop DetectionとSpanning Treeのレジスタ差分が必要である。

#### XDATA変数とASICレジスタの区別

次はASICレジスタではなく、8051 XDATA上の設定・状態変数である。

```text
0x186F/1870   Time Interval（16-bit、秒）
0x1871        Recover Time（8-bit、0または4～255）
0x187A        Loop mode/enable状態
0x1874～1879  48-bit値等の組立て／一時領域
0x1897        ループ設定構造体ポインタ
0x1D24～1D34  ASICレジスタI/O用の一時バッファ
```

これらの`0x18xx`、`0x1Dxx`をASICアドレスとして扱わない。

#### RTLPlayground現行実装との関係

RTLPlaygroundは現在、純正の`0x106C`系ハードウェアRLDPを使用していない。

```text
現行のloopdetect:
  - ソフトウェアタイマー
  - 独自EtherType 0x9000
  - CPU転送用RMA/L2 multicast entry
  - 0x5310 STP Disabledによるポート遮断
  - 手動clearによる解除
```

純正FWは、少なくとも`0x106C`、`0x1070`、`0x1074`、`0x1084`、`0x1088`を一体として使用している。したがって、この一群をハードウェアRLDP/RLPP設定ブロックとして扱うのが現状もっとも妥当である。

### 3.6 無ループ時のパケットキャプチャ

対象キャプチャ:

```text
LoopDetect..pcapng
対象パケット数: 68
キャプチャ時間: 約12秒
ドロップ数: 0
```

ループ検知を有効にし、物理ループを作成していない状態で、次のフレームが6本観測された。

```text
宛先MAC:      ff:ff:ff:ff:ff:ff
送信元MAC:    1c:2a:a3:33:0b:49
EtherType:    0x8899
VLANタグ:     なし
フレーム長:   60 bytes
```

6本すべて同じ内容であった。

```text
ff ff ff ff ff ff
1c 2a a3 33 0b 49
88 99
23 39 40 f2 54 f2 a0 49 0b 00 00 2a 1c 04
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
```

タイムスタンプ差は次のとおりである。

```text
2.000014 sec
1.999677 sec
4.000224 sec
2.000366 sec
1.999978 sec
```

通常は約2秒周期で送信されている。1回だけ4秒間隔になっているが、キャプチャ統計上のドロップ数は0のため、恒久的な送信停止、計時の誤差、スイッチ側での送信間引き、対象ポートへの到達条件のいずれかを別途確認する必要がある。

EtherType `0x8899` はRTLPlaygroundでCPUポート転送に使用しているRealtekタグと同じ値である。一方、キャプチャした後続6バイトは現在の `struct rtl_tag` の通常形式（version `0x04`、reason、flags、port mask）とは一致しない。

このため、今回のフレームは次のどちらかとして扱う。

1. EtherType `0x8899` を使用する外向きRLDP/RLPPプローブ
2. ASIC内部のRealtekタグが別形式のまま外部ポートへ出たフレーム

現時点では (1) の可能性が高いが、物理ループ未作成時の送信フレームだけでは確定できない。

既存のソフトウェア式ループ検出との明確な差分は次のとおりである。

| 項目 | 純正FWの観測 | RTLPlayground現行実装 |
| --- | --- | --- |
| 宛先MAC | `ff:ff:ff:ff:ff:ff` | `01:80:c2:00:00:0f` |
| wire EtherType | `0x8899` | `0x9000` |
| 送信周期 | 約2秒 | 2秒 |
| フレーム長 | 60 bytes | 最低長に基づく構造 |
| ペイロード変化 | 6フレームで変化なし | 2秒ごとに32-bitランダムtokenを更新 |

ペイロード中の14バイトの意味と、ポートごとの内容差はまだ特定していない。特に次を追加キャプチャで比較する。

- 複数ポートからの同時送信
- 再起動後の値
- Web画面からLoop DetectionをON/OFF
- Spanning Treeとの切り替え
- interval/recover値の変更
- 機器MACの変更可能な環境
- 他のRealtek純正機器への接続

今回のキャプチャから確定できるのは、無ループ時でもブロードキャストプローブ候補を約2秒周期で送信していること、および送信フレームの固定部分である。

### 3.7 物理ループ作成時のパケットキャプチャ

対象キャプチャ:

```text
LoopDetect_Loop.pcapng
対象パケット数: 73
キャプチャ時間: 約24秒
ドロップ数: 0
操作: キャプチャ開始後に物理ポート3と4を接続
```

EtherType `0x8899` のフレームは12本観測された。12本すべて、無ループ時に観測したフレームと完全に一致していた。

```text
宛先MAC:      ff:ff:ff:ff:ff:ff
送信元MAC:    1c:2a:a3:33:0b:49
EtherType:    0x8899
VLANタグ:     なし
フレーム長:   60 bytes
内容:         無ループ時の6フレームと完全一致
```

キャプチャ開始からの送信時刻は次のとおりである。

```text
0 sec
2 sec
4 sec
8 sec
10 sec
12 sec
14 sec
16 sec
18 sec
20 sec
22 sec
24 sec
```

したがって、6秒時点には1回分の送信がキャプチャされず、4秒間隔になった。これ以外は2秒周期である。これは次の可能性がある。

1. 物理ループ作成に伴い、検出・ポート遮断処理が動作した
2. ループ検出処理中に一時的に送信対象ポート構成が変化した
3. プローブ送信タイミングとキャプチャ開始時点の偶然のずれ
4. スイッチがプローブを特定状態では送信しない

無ループキャプチャでも同様に4秒間隔が1回存在するため、6秒時点の欠落だけを物理ループ検出の証拠とはできない。実際にケーブルを接続した時刻、ポート3/4のWeb表示、LED状態を同時記録する必要がある。

物理ループ後も次の傾向が確認できる。

- `0x8899` フレームの形式が変化しない
- シーケンス番号やランダム値に見える部分が増加しない
- ブロードキャストストームは観測されない
- 同じフレームの急速な複製や連続再送は観測されない
- キャプチャされたIP通信は、その後も継続している

このことから、フレームはポートを循環する前に受信ASICで消費されるか、検出後すぐに対象ポートが遮断され、外部へ重複転送されない可能性が高い。どちらのポートが遮断されたか、また遮断がTX、RX、両方向のどれかは、この1ポートからのキャプチャだけでは判別できない。

### 3.8 キャプチャから得た制約

無ループ時と物理ループ時のプローブ候補は、以下が一致する。

| 項目 | 一致結果 |
| --- | --- |
| 宛先MAC | 一致 |
| 送信元MAC | 一致 |
| EtherType | 一致 |
| フレーム長 | 一致 |
| 全ペイロード | 一致 |
| 通常周期 | 約2秒で一致 |

したがって、外部観測できるフレームの内容だけから、現在の送信ポートやループ検出状態を識別することはできない。送信ポートIDは、CPU側の内部タグまたはASIC状態として管理され、外向きフレームから除去されている可能性がある。

実装再現には、次の3種類の情報を対応付ける必要がある。

```text
外向き0x8899フレーム
  ↔ ASIC内部の出力ポートまたはVLAN
  ↔ ループ受信時に変化するレジスタ・ポート状態
```

物理ループ試験では、パケットキャプチャとは別に次を同一時刻で記録すると確定性が上がる。

- ポート3と4のケーブル接続時刻
- 純正Web UIのLoop State/Loop Status
- 各ポートLEDの色・点滅
- ポート3と4のリンク・遮断状態
- 直前と直後のレジスタダンプ
- ループ解除時刻
- recover_time経過後の状態

### 3.9 純正Web UIでの確認条件

キャプチャ時のWeb UI設定は、画像から次のとおり確認できた。

```text
Loop function: Loop Detection
Time Interval: 2 Second
Recover Time: 10 Second
```

画面上の有効リンク状態では、ポート3～6が2.5G/1Gまたは10Gとして青色表示され、ポート1～2はDownの灰色である。物理ポート3と4の接続後、どちらのポートがLoop状態へ変化したかを示す画像は含まれていない。

この設定により、キャプチャで観測された通常の2秒周期は、UIの `Time Interval=2` と直接対応することを確認できる。少なくとも今回の機器・モードでは次の単位である。

```text
interval_time = 2
実送信周期  = 約2秒
```

一方、6秒時点に見えた4秒間隔は、回復時間10秒とは一致しない。10秒回復と時間が重なる停止がないため、単純な10秒の遮断・回復周期では説明できない。

なお、キャプチャ対象PCがリンクしていたポートからは、物理ループを形成したポート3・4とは別の出口としてプローブが継続観測されている。そのため、全スイッチで送信が停止したのではなく、次のいずれかと考えられる。

- プローブ送信と対象ポートのマスクが、ループ状態に応じて変化
- PC接続ポートは正常な2秒送信を継続
- ポート3または4だけが遮断され、外部へループバックパケットが出ない
- 4秒間隔はキャプチャ対象ポートの受信状態またはスイッチ側タスク遅延による

`Recover Time=10` の動作確認には、ポート遮断後10秒以上の状態変化を連続記録し、ループを解除した場合と、ループを維持したままの両方を比較する必要がある。

### 3.10 Recover Time発生後のポート1キャプチャ

対象キャプチャ:

```text
LoopDetect_Recovery発生後.pcapng
対象パケット数: 538643
キャプチャ時間: 約26.306秒
キャプチャ容量: 92670768 bytes
合計受信データ: 65738828 bytes
平均: 約20475.90 pps / 19.992 Mbps
ドロップ数: 0
```

画面ではポート3と4が赤色のLoop状態で、設定は次のとおりである。

```text
Loop function: Loop Detection
Time Interval: 2 Second
Recover Time: 10 Second
```

前半22.3秒程度では、`0x8899` プローブ以外の大きなトラフィックは観測されなかった。キャプチャ開始約23.778秒後から、122バイトのIPv6 UDPパケットが突然増幅し始めた。

```text
ストーム開始: 23.777706秒
ストーム終了: 25.342447秒
ストーム時間: 1.564741秒
フレーム数: 538540
平均: 約344172 pps
平均帯域: 約335.912 Mbps
ピーク: 約344213 pps / 約335.951 Mbps
```

増幅されたフレームは、538540個のうち538539個が完全に同一であった。

```text
Ethernet宛先: 33:33:00:01:00:02
Ethernet送信元: 38:05:25:30:4a:7f
EtherType: 0x86dd
IPv6送信元: fe80::6c06:af8e:8017:a7f5
IPv6宛先: ff02::1:2
Next Header: UDP (17)
Hop Limit: 1
UDP source port: 546
UDP destination port: 547
フレーム長: 122 bytes
```

これはIPv6 DHCPクライアントのAll_DHCP_Relay_Agents_and_ServersマルチキャストへのDHCPv6 Solicitである。メッセージには `MSFT 5.0` のベンダークラスを含む。

最初の1フレームだけUDPチェックサムが `0x417e`、残り538539フレームは `0xe3c4` で、それ以外の内容が同じである。これは最初に端末または経路上で作成されたフレームと、ループ内を再循環したフレームで変化が生じた可能性を示すが、具体的なチェックサム変換点はまだ確定していない。

ストーム中も `0x8899` プローブは24.305483秒に1回観測された。

```text
24.305483秒以前: 181603個のDHCPv6フレーム
24.305483秒以後: 356937個のDHCPv6フレーム
```

プローブ送信後すぐには停止せず、ストームは約1.037秒後の25.342447秒で停止した。次のプローブは26.306190秒に観測されたが、ストームは発生していなかった。

この時間関係と、ストーム終了後にポート3・4がLoop表示へ戻ったという画像から、次の動作モデルが最も自然である。

```text
ループ検出
  → ポート3/4のいずれかまたは両方をBlocking
  → Recover Time 10秒待機
  → 遮断を解除して再試行
  → 物理ループが残っていればDHCPv6マルチキャストが急増幅
  → 次のループ検出処理
  → ポート3/4を再度Blocking
```

Recover Timeは「ループが消えたときだけ解除する」条件ではなく、「一定時間後に遮断ポートを再試行状態へ戻す」タイマーとして動作している可能性が高い。これは安全な自動回復ではなく、再遮断まで短時間のストームが発生する挙動である。

`0x8899` フレームはこのキャプチャでも13本観測され、1件の内容がキャプチャ内ではすべて同じであった。

```text
ff ff ff ff ff ff
1c 2a a3 33 0b 49
88 99
23 10 8a 78 57 41 0b 49 0b 00 00 2a 1c 04
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
```

以前のキャプチャでは `88 99` の後が `23 39 40 f2 54 f2 a0 49 ...` であり、今回のキャプチャでは `23 10 8a 78 57 41 0b 49 ...` に変化している。キャプチャ全体では固定だが、再起動、再設定、または有効化セッションをまたぐと変化する可能性がある。

## 3.11 現時点での重要な結論

1. Loop Detectionは通常時、約2秒周期で60バイトの固定プローブ候補を送信する。
2. 物理ループを作成すると短時間内にポート3/4がLoop状態になる。
3. Recover Timeが経過するとポートの再試行が発生する可能性が高い。
4. 物理ループが残っている場合、再試行から約1秒超のストームが発生する。
5. ストームはDHCPv6のような一般マルチキャストでも増幅するため、ループ防止専用フレームに限定されない。
6. その後にLoop Detectionが再検出してポートを再遮断する。
7. RTLPlaygroundへ移植する場合、Recover Timeの自動解除前にループが消えたことを確認できる仕組みか、より短い検出間隔またはStorm Control併用が必要になる。

### 3.12 Recover Time 0秒の比較試験

対象キャプチャ:

```text
LoopDetect_Recovery発生後_0秒.pcapng
対象パケット数: 139
キャプチャ時間: 約36.206秒
キャプチャ容量: 56168 bytes
合計受信データ: 49348 bytes
平均: 約3.839 pps / 0.011 Mbps
ドロップ数: 0
```

Web UIは次の設定を示している。

```text
Loop function: Loop Detection
Time Interval: 2 Second
Recover Time: 0 Second
```

ポート3と4は、キャプチャを含む状態で赤色のLoop表示のままである。36.2秒の範囲で次のプロトコルのみが観測された。

```text
IPv4: 121
0x8899プローブ候補: 17
ARP: 1
IPv6: 0
```

この試験では、DHCPv6 Solicit、一般IPv6、マルチキャストストーム、急激なpps増加はいずれも観測されなかった。最大も非常に低い通常トラフィックであり、Recover Time 10秒の試験で観測された約34.4万ppsの増幅は発生していない。

`0x8899` フレームは17本観測され、キャプチャ内ではすべて同一だった。

```text
ff ff ff ff ff ff
1c 2a a3 33 0b 49
88 99
23 21 14 f0 ae 82 17 49 0b 00 00 2a 1c 04
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00
```

観測時刻は次のとおりである。

```text
0, 2, 6, 8, 10, 14, 16, 18, 20, 22,
24, 26, 28, 30, 32, 34, 36 秒
```

4秒間隔になる箇所が2回ある。`Time Interval=2` なのに、36秒間で予想19本より少ない17本になった。これは無ループ試験、Recover Time 10秒試験にも見られた現象で、対象ポートへの送信マスクやCPU負荷、キャプチャ位置に依存する可能性がある。

Recover Time 10秒との比較:

| 項目 | Recover Time 10秒 | Recover Time 0秒 |
| --- | ---: | ---: |
| IPv6フレーム | 538540 | 0 |
| 最高ストーム規模 | 約344213 pps | なし |
| ストーム時間 | 約1.565秒 | なし |
| ポート3/4 | 再試行後に再Loop | Loopのまま |
| 遮断解除 | 10秒後に発生した可能性が高い | 発生なし |

これらから、`Recover Time=0` は「即時に繰り返し回復する」という意味ではなく、**自動Recoveryを行わず、検出したポートを遮断状態に保持する**意味である可能性が高い。現時点では、少なくとも今回の機器では0秒設定による自動再試行は観測されなかった。

安全性を優先してRTLPlaygroundへ仕様を移植する場合、初期実装では `recover_time=0` と同じく、検出ポートの自動解除を行わない方式を基本とするのが妥当である。自動Recoveryを実装する場合は、単なる時間待ち後の解除ではなく、Storm Controlやループ消失確認を条件に含める必要がある。

### 3.13 リンクダウンによるLoop状態解除

Recover Time 0秒でポート3と4がLoop状態だった後、物理ループを解除してポート1のPCをポート3へ接続したところ、通常通信が可能になったことを確認した。

```text
操作前:
  - Recover Time=0
  - ポート3/4がLoop状態
  - 物理ループが存在

操作:
  - ポート3/4間の物理ループを解除
  - 元ポート1のPCをポート3へ接続

操作後:
  - ポート3を介してPCの通常通信が可能
```

この観測から、`Recover Time=0` の遮断は再起動まで永久に保持されるものではなく、少なくともリンクダウンを契機として解除される可能性が高い。

推定される状態遷移は次のとおりである。

```text
Loop検出
  → ポートをBlocking/Loop状態へ変更
  → Recover Time=0のため時間経過による解除なし
  → リンクダウン
  → Loop状態または遮断ビットをクリア
  → 次にリンクアップ
  → 通常Forwarding
```

これは、同じリンクが継続している限り永続遮断し、ケーブルを抜いた際に状態をリセットする一般的なポート単位の障害管理に近い。別の機器へ接続し直した時も正常化したことから、同じループ相手との再接続だけを特別に識別しているわけではない可能性が高い。

ただし、この観測だけでは次のどこで解除されたかはまだ区別できない。

- ケーブル切断によるリンクダウンイベント処理
- PC接続時の新しいリンクアップ処理
- MACテーブルまたはソフトウェア状態の再初期化
- ポート番号または送受信状態の変更
- 機能設定画面の再適用を伴った初期化

このため、リンクダウンだけでLoopビットが即時消えるのか、リンクダウンからリンクアップまでの間に消えるのかを、次の試験で確認する必要がある。

1. Recover Time 0秒でループを検出する。
2. ポート3を赤いLoop状態のまま確認する。
3. ポート3のケーブルを外し、Web UIの状態を記録する。
4. 再接続前に、可能ならレジスタとMAC/ポート状態を取得する。
5. 同じ相手を再接続する。
6. 別の端末を接続する。
7. それぞれのリンクアップ直後と2秒後の通信・Loop状態を確認する。

RTLPlaygroundの実装では、`Recover Time=0` を「手動解除まで遮断」とだけ定義せず、次の解除イベントを明示的に定義する必要がある。

- リンクダウンで解除
- リンクアップ後に再検出可能状態へ移行
- 検出履歴を一定期間保持するか、直ちに破棄するか
- 通信再開時に1～2秒間の再検出待ちを設けるか

### 3.14 ループ再接続時のARPストーム

Loop状態からリンクを落としてポートが通信可能になった後、同じループ構成を再度挿し直したところ、ARPパケットストームが確認された。

これは、リンクダウンによるLoop解除後に次の状態となることを示す。

```text
Loop状態を解除
  → 物理ポートをForwardingへ戻す
  → 同じループを再接続
  → Loop Detectionが次のプローブで検出するまで一時的に転送可能
  → ARP Request/Replyやマルチキャストが増幅
  → Loop Detectionが再検出して再度遮断
```

先に観測したDHCPv6ストームだけが特殊なものではない。ARP、DHCPv6など、ブロードキャストまたはマルチキャストで複数ポートへ出力される一般フレームが再接続直後にループ増幅の対象となる。

このことから、Loop Detectionの安全性には次の時間窓がある。

```text
リンクアップ
  |
  +-- プローブ送信、受信、判定
  |
  +-- Loop状態への再遮断
```

この期間に転送されるトラフィックはストームになる可能性がある。`Time Interval=2秒` の場合、理想値でも最大約2秒、実際の再送判定を加えるとさらに長くなる可能性がある。

再接続後にARPストームが起きたことにより、次の設計上の問題が確定した。

1. リンクダウン後はLoop状態をクリアする。
2. リンクアップ後は一度通常Forwardingへ戻る。
3. ループが残っているか再検証するまで、一般トラフィックが流れる。
4. 再検出されるまでストームを防止できない。

RTLPlaygroundで実装する場合、純正FWの挙動をそのまま再現するだけでなく、次の安全策を検討する必要がある。

- リンクアップ直後からLoop状態解除までの間、ポートをBlockingのまま維持
- Blocking中もCPUまたは制御フレームを受信できる状態を使う
- リンクアップ直後に通常の2秒周期を待たず、即時プローブを送信
- 再接続時にループ解消を確認できるまで一般転送を開始しない
- Broadcast/ARP/未知マルチキャストを一時的に制限
- Storm ControlとLoop Detectionを併用

ただし、再接続試験で必要な次の値はまだ取得できていない。

- 再接続から最初のARPコピーまでの時間
- 再接続からLoop再検出までの時間
- ARPストームの継続時間
- 最大pps・Mbps
- ARP Request/Replyの宛先と送信元
- ストーム中の `0x8899` プローブとのタイミング

これらは専用pcapng、再接続時刻、ポートLED/Web状態を同時に取得して測定する。

### 3.15 Ghidraによる純正RLDPレジスタ解析

Ghidra 12.2、8051 Big Endianで、純正FWのBANK0およびBANK9/10/11/13を解析した。

レジスタの役割、bit、XDATAとの区別は[3.5.1 レジスタ整理表](#351-レジスタ整理表)へ集約した。この節は逆解析経路の記録とする。

```text
Common BANK0
  0x2CA5 -> BANK9 CODE:819D  (setter)
  0x2CAB -> BANK9 CODE:841E  (getter)

BANK9
  -> helper 0x2D6B / 0x2D71 / 0x2D77 / 0x2D83 / 0x2D89
  -> BANK10
  -> 0x31C7 / 0x31CD
  -> BANK13 CODE:6A67 / 6AAD
  -> SFR 0xA0～0xA7
```

今回追加で確認したことは次のとおりである。

1. `0x1074`のlow/high 16-bitへ、Time Intervalを1000倍して同じ値を書き込む。
2. `0x1070`のlow/high 8-bitへは、別経路で固定値4を書き込む。
3. UI Recovery TimeはXDATA `0x1871`で管理し、0または4以上を受理する。
4. `0x1090`を読出し、ポートbitとANDしてLoop状態を判定する。
5. `0x1084/0x1088`は6バイトの構成値から生成される。

追加解析により、`0x1084/0x1088`の6バイトが48-bitのloop identifier候補である
ことが判明した。その後の再照合で`0x4E1C`はPVID registerと判明し、
per-port RLDP制御ではないため、実装対象から除外した。

逆解析成果物:

```text
C:\Tools\ghidra-work\bank09-rldp-apply.txt
C:\Tools\ghidra-work\bank09-rldp-companion.txt
C:\Tools\ghidra-work\bank10-rldp-helpers.txt
C:\Tools\ghidra-work\bank11-rldp-callers.txt
C:\Tools\ghidra-work\bank11-port-state.txt
C:\Tools\ghidra-work\bank13-regio.txt
```

次に確認する項目:

1. `0x1084/0x1088`の実機値が保存MAC `1C:2A:A3:33:0B:49` と一致するか
2. `0x106C` bit 2の正式名
3. 真のASIC per-port RLDP selector
4. `0x1070=4`の正式な意味
5. `0x1090`のRecovery/link-down時の自動クリア条件

## 4. 未確定事項

静的文字列解析だけでは次は確定できない。

1. RLDPとRLPPが利用するEthernetフレーム形式
2. 宛先MAC、Source MAC、EtherType、VLANタグの有無
3. ペイロード内のマジック値、ポートID、乱数、シーケンス番号
4. フレーム長とパディング
5. `0x1070=4` の正式な意味
6. Recovery Time 4～255秒時のポート単位タイマーと再試行判定
7. ASIC per-port RLDP selectorのregister addressとfield
8. 遮断対象が送信ポートか受信ポートか
9. ハードウェアがフレーム生成・検出・遮断を行う範囲
10. 複数VLANにまたがる場合の送信・受信条件
11. LAG、ポートミラー、STP、障害LEDとの相互作用
12. 他社機器や別Realtekファームウェアとの互換性
13. 設定保存形式と完全な状態復元条件
14. `0x8899` フレームがRLDP/RLPP外部プロトコルか、異なる形式の内部タグか
15. 6本の固定ペイロードのうち、送信ポート、シーケンス、機器IDを表すフィールド
16. 物理ループ時に変化する外部フレームが存在しないのか、ASIC内部で吸収されたのか
17. ポート3と4のどちらが遮断対象となるか
18. ループ検出時に送信周期が一時的に変化するか
19. Recover Time経過後、Loop状態を解除する正確なASIC/ソフトウェア順序

## 4.1 ASIC長時間loopストームとbackend切替

GUIのBackend selectorは`loop_en` change handler内にchange listenerが
定義されていたため、初回enable操作前には切替不能だった。また、
`loop_set_backend()`はactive/blocked状態を一律拒否していた。

修正後は旧backendをoffし、blocked状態をclearしてreadbackし、ASICから
離れる場合はRLPP bit 5もclearしてから新backendへ切替える。

Recovery 0は時間経過で再開しない設定であり、今回の長時間ストーム原因では
なかった。`0x1090`の0→1を検出したときに対象ポートを`0x5310`のloop block
stateにも同期し、0へ戻るtransitionで解除するよう変更した。これにより
ASIC status表示だけでなく実際の転送経路を二重に停止する。

## 5. RTLPlayground実測キャプチャ（`LoopDetect_2.pcapng`）

121パケット中、loop probe候補は4フレームで、すべて次の形式だった。

```text
length:       60 bytes
destination:  01:80:C2:00:00:0F
source:       1C:2A:A3:1A:78:E2
EtherType:    0x9000
tx port:      logical port 4
switch ID:    1C:2A:A3:1A:78:E2
interval:     1.999999 / 2.000151 / 1.999854 sec
```

末尾の4-byte tokenは4フレームすべて異なり、`RTLP`、version 2、tx port、
switch IDの構造も現行Software backendと一致する。したがって、このキャプチャ
はASIC RLDP/RLPP (`0x8899`) ではなくSoftware backendのプローブである。

画面の「最後の検出 4→3 (6)」は、payloadのtx port 4と受信側logical port 3の
記録に対応する。状態欄がすべて通常でもlast detectionは履歴として残るため、
未blocked時の画面と矛盾しない。

対象機HORACO HC-SWTG124ASはRTL8372Nであり、初回実装の`isRTL8373`限定が
Software backend選択の原因だった。ASIC対応判定は`SOC_FAMILY == RTL837X`へ
変更し、RTL8372でもASIC RLDP/RLPPを既定backendとした。

## 6. ASIC置換後の実機キャプチャ

### 6.1 ループなし（`LoopDetect_3.pcapng`）

```text
packets:       45
duration:      0.863 sec
RLDP:          1 frame
EtherType:     0x8899
source MAC:    00:E0:4C:00:00:00
destination:   FF:FF:FF:FF:FF:FF
length:        60 bytes
```

`/loop.json`は次を返した。

```json
{"on":true,"backend":"asic","count":2,"lastTx":-1,"lastRx":4}
```

Port3/4を含む全ポートが`blocked:false`であり、Software backendの`0x9000`
フレームは存在しなかった。これによりRTL8372NでASIC backendが実際に動作し、
`0x1090` readbackもWeb APIへ反映されることを確認した。

### 6.2 Port3–4 loop（`LoopDetect_3_port3-4Loop.pcapng`）

```text
packets:       93
duration:      6.697 sec
RLDP:          4 frames
interval:      2.000038 / 1.999952 / 2.000877 sec
IPv6:          0
ARP:           0
storm:         なし
```

`/loop.json`は次を返した。

```json
{"on":true,"backend":"asic","count":4,"lastTx":-1,
 "ports":[
   {"port":3,"probe":true,"blocked":true,"link":true},
   {"port":4,"probe":true,"blocked":true,"link":true}
 ]}
```

loop countは2から4へ増え、Port3/4の2bitが同じ状態遷移で
`0x1090`に現れた。hardware block中もlinkは維持されるため、Web状態表示、
転送遮断、リンク状態の分離が成立している。Recovery 0相当で6.7秒観測中に
再開はなく、ARP/DHCPv6 stormもなかった。

### 6.3 残る差異

ASICフレームのEther header source MACは`00:E0:4C:00:00:00`で、switchの
`1C:2A:A3:1A:78:E2`ではない。一方でペイロード中には設定済みのloop
identifierの一部が反映され、hardware loop detectionは正常に動作した。

したがって`0x1084/0x1088`はloop identifierとしては反映されているが、ASIC
generated frameのEthernet source MACを設定する別レジスタはまだ残っている。
現時点でブロック機能への影響はないが、複数スイッチ運用やフレーム識別の
厳密性を考慮し、source MAC registerを追加解析する。

追加の公開RTL837x register map照合で`0x1078`がRLDP TX port maskであることを
確認した。このレジスタは1bit/portで、PVID用`0x4E1C`と独立している。
RTLPlaygroundはread-modify-writeとreadbackを使って
`loopdetect <port> enable|disable`をASICへ直接反映できるため、Web UIの
ASIC per-port toggle制限も解除した。

## 7. Time Interval UI設定の実機確認（`LoopDetect_4.pcapng`）

Web UIでTime Intervalを4秒へ設定した場合:

```text
packets:       178
duration:      9.256 sec
RLDP frames:   2
EtherType:     0x8899
measured gap:  4.000501 sec
```

`/loop.json`はキャプチャ期間を通じて次を返した。

```json
{"backend":"asic","interval":4,"intervalMax":65,"recovery":0}
```

Software probe `0x9000` は存在せず、ASIC RLDP intervalが設定値どおり
4.0005秒になった。これにより、Web UI → CLI command history →
`loop_set_interval()` → `0x1074` readback → ASIC wire outputの一連の経路を
実機で確認した。
20. 回復タイマーが全体共通か、検出ポートごとに独立しているか
21. Recovery解除からストーム開始までの正確なイベント順序
22. ストーム終了から再遮断までの状態遷移
23. `0x8899` 後の7バイトが有効化セッションごとに変化する理由
24. DHCPv6 UDPチェックサムが再循環時に変わる箇所
25. Loop Detectionの再検出遅延を短縮できるレジスタまたは処理周期
26. `0x1090` Loop bitmapがリンクダウン時とリンクアップ時のどちらでクリアされるか
27. 約2秒周期のプローブが2回に1回欠落する条件
28. 同じ機器を再接続した場合と、別機器を接続した場合で解除挙動が異なるか
29. ループ再接続時のARPストーム開始までの時間
30. リンクアップからLoop再検出までの遅延
31. ARPストームの最大pps・継続時間
32. リンクアップ直後のBlocking維持によって一般転送を止めつつLoopプローブを受けられるか

`recover_time=0` の基本挙動は、次のように絞り込まれた。

- 時間経過による自動再試行なし
- リンクダウンまたは再リンクアップでLoop状態を解除
- 同じループを再接続すると再検出まで一般トラフィックが流れる

0秒キャプチャでは36秒以上ストームと自動解除が発生しなかったため、「自動回復機能の無効化」の確度が高い。残るのはリンクダウン時かリンクアップ時かという解除タイミングである。

## 5. Ghidra解析手順

### 5.1 BANK0のロード

[doc/ghidra.md](doc/ghidra.md) に従い、次の設定でロードする。

```text
ファイルオフセット: 0x0002
CPUメモリ先頭:     0x0000
ロード長:           0x3FFE
プロセッサ:         generic 8051
エンディアン:       Big Endian
```

最初の2バイトはコードとして解析しない。

### 5.2 追加バンクのロード

管理機能付きファームウェアは複数のオーバーレイバンクを使用すると見込まれる。次の規則で各バンクを追加する。

| イメージオフセット | CPUアドレス |
| ---: | ---: |
| `0x04000` | `0x4000` |
| `0x10000` | `0x4000` |
| `0x1C000` | `0x4000` |
| `0x28000` | `0x4000` |
| 以降 `0xC000` ごと | `0x4000` |

各バンクの長さは `0xC000` とする。エンドオフセットまたはバンク終端が `0xFF` だけの領域はコードとして扱わない。

バンクトランポリン、割り込み、共有コード、バンクごとのコール関係を先に整理してから、通常の関数参照を追跡する。

### 5.3 初期検索対象

次の文字列を起点として逆参照を調べる。

```text
loop.cgi
loop_port.cgi
func_type
interval_time
recover_time
portEnable
Loop hander: LOOP_HANDLER_OFF!
sal_loop_config_restore()
```

主に次を追跡する。

1. CGIパラメータの検証
2. `func_type` から内部モードへの変換
3. interval/recover値のレジスタ値への変換
4. ポートビットマスクの生成
5. 設定フラッシュへの保存
6. 起動時の設定復元
7. ループ状態からWeb画面・LEDへの反映

### 5.4 レジスタアクセスの追跡

次のアドレスまたは定数を探索する。

```text
0x106C
0x1074
0x107C
0x1080
0x65F8
0x65FC
0x6600
```

値が16ビット即値として直接渡されるだけでなく、共有レジスタ読み書き関数の引数として構築される可能性がある。したがって、同じ値のバイト単位分解、上下位反転、ポインタ参照も確認する。

レジスタごとに次を表にする。

| 項目 | 記録内容 |
| --- | --- |
| 関数 | 読み書き関数と呼び出し元 |
| 操作 | read / write / set bit / clear bit / mask |
| 値 | 直前・直後の値とビットマスク |
| 条件 | 有効化、検出、回復などの状態 |
| ポート | 全ポート共通かポート別か |

### 5.5 パケット処理の追跡

CPUポート受信処理から次を探す。

- reserved multicast addressの処理
- RMA設定レジスタへのアクセス
- CPU tagの解析
- 特定EtherTypeまたはMACアドレスによる分岐
- マジック値、乱数、ポート番号の照合
- 受信ポート番号の抽出
- forwarding stateやdisable registerへの書き込み

また、パケット送信処理ではタイマーコールバック、送信フレーム生成、CPU tagへの出力ポート設定、送信バッファの再利用方法を確認する。

## 6. 実機観測計画

純正FWを使用して、スイッチとPCの間にミラーまたはタップ可能な構成を用意する。ループを作る場合は事前に管理経路を別ポートへ確保し、対象ポートを限定する。

### 6.1 パケットキャプチャ

次の各状態を個別に記録する。

1. ループ機能OFF
2. Loop Detection ON
3. Spanning Tree ON
4. ポート単位でOFFからONへ変更
5. interval/recoverの最小値・既定値・最大値
6. 2ポート間の物理ループ作成直後
7. ループ解除直後
8. 自動回復待ち
9. 再起動前後
10. 複数ポートを同時キャプチャして、ポートごとの送信内容を比較
11. 物理ループ接続・解除時刻とWeb/LED状態を同時記録
12. `Recover Time=10` 中の状態を1秒単位で観測
13. ループを維持した状態と10秒後の自動再試行を比較
14. Recovery直前・直後のポート状態を1秒未満の単位で記録
15. Recovery前後でDHCPv6や他のマルチキャストを意図的に送信し、増幅の開始条件を確認
16. Storm Controlのしきい値併用時にキャプチャ量がどう制限されるかを測定
17. Recover Time 0秒のLoopポートを手動解除、リンクダウン、機能OFF、再起動で解除した場合の差を確認
18. 同じループを再接続し、ARP増幅と再検出までの時間をpcapngで測定
19. リンクアップ直後の即時プローブ送信と通常2秒周期の違いを測定

各フレームについて次を記録する。

- キャプチャ時刻
- 送信ポート・受信ポート
- 宛先MAC・送信元MAC
- EtherType
- VLAN ID
- CPU tagの有無
- フレーム長
- ペイロードhex dump
- 前回の同種フレームからの時間差
- VLAN単位の受信有無
- 同一内容のプローブが他ポートへ到達するか
- 通常の2秒周期から4秒周期へ変化した場合の前後状態
- 物理接続・Web状態・LED状態・キャプチャ時刻の対応
- Loop State/Loop Statusの状態変化と、10秒回復タイマーの対応

### 6.2 パラメータ差分

`interval_time` を変更し、実際の送信周期を測定して単位と変換式を特定する。

```text
実周期 = a * interval_time + b
```

同様に `recover_time` を変更し、遮断開始から自動回復までの時間を測定する。

### 6.3 レジスタ差分

可能な範囲で純正FW動作中に次の状態のレジスタを取得する。

- 機能OFF
- ON
- ループ検出前
- 検出直後
- 遮断中
- 回復開始
- 回復完了

レジスタダンプは値だけでなく、取得時刻、ポートリンク状態、VLAN設定、STP状態も同時に保存する。

## 7. 解析結果の整理形式

各レジスタまたは機能について、確度と根拠を記録する。

```text
名前:
アドレス:
読み書き:
有効化ビット:
値の単位:
確認方法:
確度:
仮説:
反証となる観測:
RTLPlaygroundへの移植可否:
```

根拠は次の順で優先する。

1. 実機で再現できたパケットと状態変化
2. レジスタ差分
3. 逆アセンブルで確認した制御フロー
4. UIやデバッグ文字列
5. 名称や類似コードからの推測

## 8. RTLPlaygroundへの実装方針

### 8.1 第1段階: 仕様の固定

完全なハードウェアRLDP実装に着手する前に、次を文書化する。

- 対応モード
- 設定値と単位
- プローブ形式
- 遮断対象
- 自動回復条件
- VLAN/LAG/STPとの関係
- 対応しない状態とエラー表示

### 8.2 第2段階: ドライバ境界

既存の `rtl837x_loop.c` は、現時点ではソフトウェアプローブ方式を実装している。次の境界を明確にし、方式を混在させない。

- ソフトウェアプローブバックエンド
- ASIC RLDP/RLPPバックエンド
- 共通の状態、設定、CLI、Web API
- 独立したリカバリ処理

実機未確認のレジスタへ「とりあえず書き込む」実装は行わない。

### 8.3 第3段階: 最小実装

1ポートではなく、まず2ポートだけを対象に次を実現する。

1. 既定設定でON
2. 管理対象VLANでプローブ送信
3. 自分自身のプローブを検出
4. 受信ポートをBlockingへ変更
5. 状態をCLI/Webへ報告
6. ループ解除または`recover_time`経過後に回復

### 8.4 第4段階: 互換性試験

次の組み合わせを試験する。

- 純正Realtek FW対純正Realtek FW
- 純正FW対RTLPlayground
- RTLPlayground対RTLPlayground
- VLANあり・なし
- tagged/untagged混在
- LAG内の各メンバー
- STP有効・無効
- リンクダウン中の遮断・復旧

## 9. 完了条件

次を満たした時点で解析が完了したとする。

- RLDPとRLPPのモード対応を証明できる
- `0x8899` フレームのプロトコル上の役割を確定できる
- フレーム形式をbyte単位で記述できる
- ポート番号、シーケンス、乱数、機器IDの各フィールドを識別できる
- interval/recoverの単位と上限を実測で確認できる
- 有効化・検出・遮断・回復で変化するレジスタを特定できる
- ポートごとの設定ビットを特定できる
- 純正FW間で確認した設定とRTLPlayground実装の差を説明できる
- 非対応事項を明示したテスト結果と制限事項がある
- 無ループ時と物理ループ時のパケット差分が説明できる
- 遮断対象ポートと遮断方向を実測で特定できる
- Recover Timeの解除・再試行・再遮断の状態遷移を実測で記録できる
- Recover Time 0秒では自動解除せず遮断を維持することを再現試験で確認できる
- リンクダウン後・リンクアップ直後のLoop状態と一般転送可否を記録できる
- 同じループの再接続時にARPストームが発生する時間窓を説明できる
- Recoveryによるストーム時間を許容値以下に抑える方式を設計できる

以上までは、純正FWのバイナリ解析と安全な実機観測のみを用いる。未確認の非公開レジスタ操作を恒久設定へ組み込まない。
