# DHCPD 機能設計書

## 1. 目的

RTL8372/RTL8373ファームウェアに、管理ネットワーク向けの小規模DHCPサーバー機能を追加する。

既存のDHCPクライアント、uIP UDPスタック、CLI、起動設定、Web UIを再利用し、8051のSRAMとコード領域を過度に消費しない構成とする。

## 2. 初期実装の対象範囲

初期実装では、以下を対象とする。

- 管理VLAN上の単一IPv4サブネット
- DHCPプロトコルの基本4ウェイ交換
  - DHCPDISCOVER
  - DHCPOFFER
  - DHCPREQUEST
  - DHCPACK
- DHCPNAK
- 動的アドレスプール
- 最大32件のRAMリース
- サブネットマスク、ゲートウェイ、DNS、リース時間の配布
- CLIによる設定・起動・停止・状態確認
- 起動設定ファイルへの永続化
- Web UIによる設定とリース一覧表示
- JSON API
- DHCPクライアントとの排他動作

以下は初期実装の対象外とする。

- DHCPリレー
- 複数サブネット・複数管理VLAN
- MACアドレス単位の固定IP予約
- リースDBのフラッシュ永続化
- BOOTP専用クライアント
- PXE、TFTP、Option 66/67
- IPv6 DHCP
- DHCP failover
- 競合検査を目的としたARP probe

## 3. 動作条件

DHCPDは、以下の条件をすべて満たす場合にのみ開始できるものとする。

1. スイッチ管理IPが静的設定である。
2. DHCPDアドレスプールが有効な範囲である。
3. プール開始・終了アドレス、スイッチ管理IPが同一サブネットに属する。
4. 管理IPはプールに含めない。
5. プール内の利用可能アドレス数が16以下である。
6. DHCPクライアントが停止している。

DHCPクライアントを有効にする場合は、DHCPDを停止してから開始する。両方を同時に有効にしない。

## 4. 全体構成

### 4.1 追加モジュール

```text
dhcpd.c
dhcpd.h
```

DHCPクライアントは既存の `dhcp.c` / `dhcp.h` を維持し、共通定義が必要な場合は小規模なDHCP共通ヘッダーへ移動する。

### 4.2 既存機能との接続

- `udp_apps.c`
  - UDP 67受信を `dhcpd_callback()` へ転送
  - DHCPクライアントはUDP 68を継続して使用
- `rtlplayground.c`
  - DHCPDの1秒周期タイマー処理をメインループへ接続
  - リース期限切れを処理
- `cmd_parser.c`
  - DHCPD CLIを追加
- `httpd/page_impl.c`
  - DHCPD状態・リース一覧JSONを追加
- `html/app.js`
  - DHCPD設定画面とリース一覧を追加
- `html/index.html`
  - DHCPD画面を追加
- `Makefile`
  - `dhcpd.c` をビルド対象へ追加

## 5. CLI仕様

### 5.1 サービス制御

```text
dhcpd on
dhcpd off
dhcpd status
```

- `dhcpd on`
  - 設定値を検証
  - DHCPクライアントを停止
  - UDP 67をbind
  - リース期限管理を開始
- `dhcpd off`
  - UDP接続を削除
  - 新規割当を停止
  - RAM上のリースを全削除
- `dhcpd status`
  - 有効状態、プール範囲、使用数、最大リース数、次の期限切れを表示

### 5.2 プール・オプション設定

```text
dhcpd pool <start-ip> <end-ip>
dhcpd netmask <ip-address>
dhcpd gateway <ip-address>
dhcpd dns <primary-ip> [secondary-ip]
dhcpd lease <seconds>
```

設定変更後の値は起動設定へ保存可能とする。実際の再送・有効化は `dhcpd on` 時に反映する。

### 5.3 リース管理

```text
dhcpd leases
dhcpd clear
dhcpd clear <client-mac>
```

- `dhcpd leases`
  - MAC、IPv4アドレス、残り時間、状態を表示
- `dhcpd clear`
  - 全動的リースを削除
- `dhcpd clear <client-mac>`
  - 指定クライアントのリースのみ削除

リース削除はランタイム操作とし、起動設定へ保存しない。

### 5.4 永続化コマンド

起動設定として保存するコマンドは以下とする。

```text
dhcpd pool <start-ip> <end-ip>
dhcpd netmask <ip-address>
dhcpd gateway <ip-address>
dhcpd dns <primary-ip> [secondary-ip]
dhcpd lease <seconds>
dhcpd on
dhcpd off
```

Web UIの設定保存時は、同種設定を1件だけ残し、最新値で上書きする。

## 6. 状態モデル

### 6.1 サーバー状態

```c
enum dhcpd_state {
    DHCPD_OFF,
    DHCPD_READY,
};
```

DHCPD自体はリクエストごとの接続状態を持たず、受信メッセージの内容とリース表を用いて応答する。

### 6.2 リース状態

```c
enum dhcpd_lease_state {
    DHCPD_LEASE_FREE,
    DHCPD_LEASE_OFFERED,
    DHCPD_LEASE_BOUND,
    DHCPD_LEASE_DECLINED,
};
```

各リースは以下を保持する。

```text
client MAC       6 byte
transaction ID   4 byte
IPv4 address     4 byte
remaining time  4 byte または2 byte
state            1 byte
```

SRAM節約のため、IPv4アドレスはプール先頭からのオフセットとして保持できる場合は1 byteに縮小する。

初期上限は32件とする。

## 7. DHCPメッセージ処理

### 7.1 共通受信検証

受信時に以下を検証する。

- UDP宛先ポートが67
- BOOTP opcodeが1 (`BOOTREQUEST`)
- ハードウェアタイプがEthernet
- ハードウェアアドレス長が6
- DHCP magic cookie
- DHCP Message Type option
- DHCP packet長の範囲
- option長が受信バッファ内に収まること

`siaddr`、`giaddr`、不正option長は初期実装では受理せず破棄する。

### 7.2 DHCPDISCOVER

処理順序は以下とする。

1. 同一クライアントMACの既存BOUNDまたはOFFEREDリースを検索
2. 見つからない場合は空きアドレスを検索
3. リースをOFFEREDにして短いoffer保持時間を設定
4. DHCPOFFERをクライアントへ返す

既存リースがあれば、可能な限り同じIPを再提示する。

### 7.3 DHCPREQUEST

要求アドレスは以下から取得する。

1. Option 50 `Requested IP Address`
2. `ciaddr`

以下のいずれかに該当する場合はDHCPNAKを返す。

- 要求IPがプール外
- 要求IPが別クライアントに割当済み
- リースの再検証に失敗

Server Identifierが他サーバーを指すREQUESTは、このサーバー宛てではないため
NAKせず破棄する。

受理時はリースをBOUNDへ移し、フルリース時間を設定してDHCPACKを送る。

### 7.4 DHCPDECLINE

初期実装では、該当IPをDECLINED状態として300秒保持し、割当候補から除外する。

### 7.5 DHCPRELEASE

該当MAC/IPのBOUNDリースを解放する。Server Identifierが自サーバーを指し、
`ciaddr`が保存済みリースIPと一致する場合だけ解放する。

応答は送信しない。

### 7.6 DHCPINFORM

初期実装では対応しない。破棄する。

## 8. DHCP応答オプション

DHCPOFFERとDHCPACKには、最小限次のoptionを含める。

- 53: DHCP Message Type
- 54: Server Identifier
- 51: IP Address Lease Time
- 1: Subnet Mask
- 3: Router
- 6: Domain Name Server
- 58: Renewal Time
- 59: Rebinding Time
- 255: End

DNSを複数指定した場合も、利用可能な範囲で最大2件を返す。

ブロードキャストビット、リレーの有無、クライアントの `ciaddr` に応じた応答先は初期版で明示的に定義する。リレーなしのローカルサブネットでは、DHCPOFFERとDHCPACKをUDP 68へブロードキャストする。

## 9. リース管理

### 9.1 割当方式

プールの先頭から順に検索し、最初の空きアドレスを選択する。

既存MACを優先して次の順序で再利用する。

1. 同一MACのBOUND
2. 同一MACのOFFERED
3. プール内の最初のFREE

### 9.2 期限管理

1秒周期で各リースの残り時間を減算する。

時間0になったOFFEREDまたはBOUNDリースはFREEへ戻す。UDP 67の受信が発生しなくても、メインループのタイマーから期限管理を実施する。

### 9.3 再起動

リースはRAM上の状態であり、スイッチ再起動時には消失する。

起動設定はDHCPDの設定と有効状態だけを復元する。リース履歴は復元しない。

## 10. DHCPクライアントとの排他

`dhcpd on` 実行時にDHCPクライアントが動作中なら、DHCPクライアントを停止してからDHCPDを開始する。

`ip dhcp` 実行時にDHCPDが動作中なら、DHCPDを停止してからDHCPクライアントを開始する。

設定ファイルの行順に依存せず、最後に成功したコマンドのサービスを有効にする。

## 11. JSON API

### 11.1 GET `/dhcpd.json`

返却する項目は以下とする。

```text
enabled
poolStart
poolEnd
netmask
gateway
dns1
dns2
leaseTime
used
maximum
leases[]
```

各 `leases[]` 要素:

```text
mac
ip
state
remaining
```

APIは認証済みセッションでのみアクセス可能とする。

`used` と `leases[]` は、OFFERED、BOUND、DECLINEDのすべてを占有中として
含める。DECLINEDの隔離期限中も、そのアドレスは再割当に使用しない。

設定変更と解除操作は既存の `/cmd` エンドポイントを利用する。

## 12. Web UI

System画面または独立したDHCPD画面に以下を表示する。

- 有効/無効
- プール開始・終了IP
- サブネットマスク
- ゲートウェイ
- DNS
- リース時間
- 使用中件数
- リース一覧
- 全解除・個別解除

既存の他サービスと同様に、保存後は設定文法を検証し、最新設定だけを起動設定へ保存する。

## 13. 8051リソース方針

### 13.1 SRAM/XRAM

- DHCPD本体状態はXRAMへ配置
- ループ内の大きなローカル構造体を作らない
- 受信/送信共通の `uip_buf` を再利用
- 追加バッファを持たない
- リース32件を上限とする
- IPv4アドレスは可能ならオフセット化

### 13.2 コード領域

- DHCPD本体を専用バンクへ配置
- 受信option解析は共通の小さな関数へ集約
- UI表示とプロトコル処理を分離
- 文字列を必要最小限にし、状態表示文字列を共通化

### 13.3 OSEG

- 受信処理のローカル変数を最小化
- ループカウンタは内部RAMへ不要に残さない
- 長い処理は専用関数へ分ける
- ビルド時に `Could not get 8 consecutive bytes in internal RAM` を確認

## 14. エラー処理

- 無効なDHCPパケットは破棄し、状態を変更しない
- プールが満杯ならDHCPOFFERを送らない
- DHCP設定が不正なら `dhcpd on` を拒否
- UDPソケット確保失敗を明示的にログ出力
- DHCPクライアントとの共存要求は自動的に相手側を停止
- Web/APIの不正コマンドはHTTP 400または既存CLIエラーを返す

## 15. テスト計画

### 15.1 ホスト単体テスト

- DHCPDISCOVER解析とDHCPOFFER生成
- DHCPREQUESTからDHCPACK生成
- DHCPNAK条件
- DHCP cookie、option長、切り詰めパケット
- 同一MACへの同一IP再割当
- プール枯渇
- 期限切れ
- RELEASE処理
- DHCPクライアントとの排他
- ポート1〜9を含む管理ネットワーク状態

### 15.2 統合テスト

- 既存DNS/NTP/syslog/DHCPクライアントとのUDP共存
- `/dhcpd.json` のJSON妥当性
- 設定保存時の重複排除
- VLAN/PVID変更後の管理ネットワーク挙動

### 15.3 ファームウェアビルド

- 代表的なRTL8372 1機種
- 代表的なRTL8373 1機種
- BANKごとのコード占有量
- XRAM使用量
- OSEG使用量

## 16. 実装順序

1. 共通DHCP定義の整理
2. DHCPD状態・リース構造の追加
3. UDP受信とプロトコル解析
4. OFFER/ACK/NAK生成
5. リース期限管理
6. CLI
7. DHCPクライアントとの排他
8. JSON API
9. Web UI
10. 設定保存と重複排除
11. ホストテスト
12. 代表機種ビルドと8051リソース確認
13. 実機相互運用テスト
14. ドキュメント確定

## 17. 判断・確認が必要な項目

実装前に以下を確認する。

- 最大リース数は32件とする
- DHCPDを管理VLAN限定でよいか
- プール外の静的管理IPとの重複をどこまで自動検出するか
- DHCPDECLINEをどの程度扱うか
- DHCPD有効時のWeb UIをSystem画面に置くか、独立タブにするか

初期設定は、最大32リース、管理VLAN限定、専用DHCP画面である。
