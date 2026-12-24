# RTLPlayground

RTL8372/RTL8373搭載2.5GbEスイッチを対象にした、上級者向けファームウェア開発環境です。

これらのデバイスには、基本的に同じハードウェアを使用した管理機能付き版と管理機能なし版が販売されています。本プロジェクトの目的は、管理機能なしの機器にも、管理VLAN、DHCPサーバー、多言語対応、IPv6、TLS暗号化Webページなどの機能を提供することです。ただし、現時点で利用できるのは次の機能です。

- マウスオーバーで詳細情報を表示するモダンなWebインターフェース
- すべての機能を設定できるシリアルコンソール
- マルチキャストストリーミングを設定するIGMP
- ローカル側とリンク相手側が通知する速度設定の詳細表示、およびローカル側での速度設定
- ジャンボフレーム対応や特定機器向けMTU制限のための、ポート単位のフレームサイズ設定
- ポート単位で設定できるEEE（Energy Efficient Ethernet）。リンク相手が対応する機能とポートのEEE状態を詳しく表示
- VLAN設定
- 挿入されたSFPモジュールの情報、および温度・受信/送信電力などのセンサー値をCLIとWebのマウスオーバー表示で確認
- ミラー設定
- リンクアグリゲーショングループの構成
- ポートパケット統計の詳細表示
- Webインターフェースからフラッシュへの設定保存
- Web経由のファームウェア更新
- 純正Webインターフェースからファームウェア更新としてインストール
- スイッチASICのRLDPによるループ検出
- 管理サブネット用の小規模DHCPサーバー

<img width="1673" height="977" alt="GUI" src="doc/images/gui.png" />

RTL8372/RTL8373のASIC RLDPがループプローブの送信・検出を担当します。ファームウェアはASICのループ状態を監視し、検出ポートのL2エントリを消去して転送を遮断します。CPUで独自のソフトウェアループプローブを生成・処理する方式ではありません。利用条件、STPとの排他、解除方法については[doc/loop-detection.md](doc/loop-detection.md)を参照してください。スパニングツリーも利用できますが（[doc/stp.md](doc/stp.md)を参照）、簡易的な実装です。ネットワーク経由で管理するスイッチで有効にする前に、必ずその文書を読んでください。

いずれにしても、少なくともBIOSバックアップにも使用されるようなSOICクランプで純正フラッシュ内容をバックアップし、問題が発生した場合に復元できる環境がない限り、インストールは強く推奨しません。このバックアップ作業にハンダ付けの技術は不要です。

このファームウェアは、次の代表的なポート構成を持つ機器を対象としています。実際の対応状況は基板固有のPHY、SFP、LED、GPIO構成に依存します。

- 2.5GbEポート4基 + SFP+ポート2基
- 2.5GbEポート5基 + SFP+ポート1基
- 2.5GbEポート8基 + SFP+ポート1基

販売されている機器の設計は概ね共通していますが、LEDの色や種類など、構成が異なる場合があります。テスト済み機器の一覧は[対応機器](doc/supported_devices.md)を参照してください。

実用的な開発を行うにはシリアルコンソールが必要なため、ハンダ付けの技術も必要です。書き込みにはSOIC-8 PatchClampを使用するか、フラッシュチップ用のソケットをハンダ付けする必要があります。

機器を開けたくない場合は、プロジェクトのコードを使い、Ghidraなどでイメージを調べることで機器について学習できます。Webインターフェースの設計に貢献したい場合や、先に操作感を確認したい場合は、Linux上でローカルWebサーバーとして完全に動作する単独の機器シミュレーターも利用できます。

## (0) ビルド要件

次のビルド要件をインストールしてください（Debian 12/13）。
```
sudo apt install make gcc g++ pkg-config bison flex libboost-dev patch bzip2 curl xxd jq python-is-python3 libjson-c-dev zlib1g-dev
```

最初の`make`ではSDCC 4.6.0をダウンロードし、`sdcc/`内の修正を適用して`toolchain/`にビルドします。これには数分かかります。以降のビルドでは生成済みのツールチェーンを再利用します。リリース版のSDCC 4.5.0および4.6.0は、このコードの一部を誤ってコンパイルします。詳細は[SDCC bug #4153](https://sourceforge.net/p/sdcc/bugs/4153/)および[#4154](https://sourceforge.net/p/sdcc/bugs/4154/)を参照してください。これら2つの修正はr17039以降SDCC trunkに取り込まれています。3つ目のパッチは[#4070](https://sourceforge.net/p/sdcc/bugs/4070/)向けで、アセンブラーが`__sfr32`アドレス一覧の先頭バイトを欠落させる問題を修正します。このパッチは上流へ提案済みで、`SFR_DATA_U32`を再び利用できるようにします。自分でインストールしたSDCCを使用する場合は、`make CC=sdcc ...`を実行してください。

<details>
<summary>Dockerを使用する場合（クリックして展開）</summary>

### 前提条件

お使いのプラットフォームにDockerをインストールしてください。

- **Linux（Debian/Ubuntu）**: `sudo apt install docker.io`の後に`sudo usermod -aG docker $USER`を実行し、一度ログアウトして再ログイン
- **Linux（その他のディストリビューション）**: [Docker Engineインストールガイド](https://docs.docker.com/engine/install/)に従う
- **Windows**: [Docker Desktop for Windows](https://docs.docker.com/desktop/setup/install/windows-install/)をインストール
- **macOS**: [Docker Desktop for Mac](https://docs.docker.com/desktop/setup/install/mac-install/)をインストール

### 使用方法

再現可能なビルド環境を提供するDockerfileが含まれています。

```
docker build -t rtlplayground-dev .
```

ファームウェアをビルドします（`MACHINE`を対象機器名に置き換えてください。例: `DEFAULT_8C_1SFP`）。

```
docker run --rm -v $(pwd):/workspace rtlplayground-dev make MACHINE=DEFAULT_8C_1SFP
```

生成された`.bin`ファイルはホストの`output/<MACHINE>/`に出力されます。

OEM Webアップグレード用binをビルドします（ファームウェアbinのビルド後）。

```
docker run --rm -v $(pwd):/workspace rtlplayground-dev make -C installer
```

生成された`rtlplayground_oem_upgrade.bin`ファイルはホストの`installer/output/`に出力されます。

ホスト用ツールのみをビルドします。

```
docker run --rm -v $(pwd):/workspace rtlplayground-dev make -C tools
```

DockerでWebインターフェースシミュレーターを実行します。

```
docker run --rm -p 8081:8081 -v $(pwd):/workspace rtlplayground-dev \
  tools/output/httpd_sim.py /workspace/html
```

ホスト上で`config.txt`を編集してから`make`を再実行してください。ソースディレクトリがコンテナーへマウントされるため、変更は直ちに反映されます。別の機器向けにビルドする場合は`MACHINE=<name>`を指定します。これにより`machine/machines.json`内の対応するエントリが選択されます（[新しい機器の追加](doc/adding-a-device.md)を参照）。

</details>

## (1) チップへの直接書き込み、および既存のRTLPlayground機器の更新用にビルド

対象機器に一致するmachine名を指定します。例：
```
make MACHINE=DEFAULT_8C_1SFP
```
この名前により、`friendly_name`とPCBソースを含む`machine/machines.json`内の対応エントリが選択されます。`MACHINE`を指定せずに`make`を実行すると、指定可能な値を示すエラーで停止します。基板がまだ一覧にない場合は、[新しい機器の追加](doc/adding-a-device.md)を参照してください。

PCB定義から直接汎用イメージをビルドするには、`.c`拡張子を除いたソース名を指定します。
```
make PCB=PCB_K0402W_V2_0
```
これにより`machine/pcb/PCB_K0402W_V2_0.c`が選択され、machine名として`GENERIC_PCB_K0402W_V2_0`が使用されます。`PCB`または`MACHINE`のどちらか一方だけを指定してください。

機器固有の起動設定を組み込むには、`CONFIG`を指定します。
```
make MACHINE=DEFAULT_8C_1SFP CONFIG=configs/DEFAULT_8C_1SFP.txt
```
`CONFIG`の既定値は`config.txt`です。選択したファイルはイメージに組み込まれ、変更すると再ビルドが実行されます。

自動生成されるファイル名（バージョン、Gitハッシュ、machine名を含む）を維持したまま出力ディレクトリを変更するには、`OUTPUT_DIR`を指定します。
```
make MACHINE=DEFAULT_8C_1SFP OUTPUT_DIR=/tmp/firmware
```
自動生成される接尾辞を維持して先頭部分も変更するには、`OUTPUT_PREFIX`を使用します（指定した文字列がそのまま先頭に追加されます）。
```
make MACHINE=DEFAULT_8C_1SFP OUTPUT_DIR=/tmp/firmware OUTPUT_PREFIX=my-switch-
```
これにより`/tmp/firmware/my-switch-v<version>-<git>-<machine>.bin`が生成されます。`OUTPUT_DIR`内の完全なファイル名を指定するには`OUTPUT_NAME`を使用します（自動生成名を置き換えるため、バージョン/Gitの接尾辞は追加されません）。
```
make MACHINE=DEFAULT_8C_1SFP OUTPUT_DIR=/tmp/firmware OUTPUT_NAME=my-switch.bin
```
`OUTPUT_PREFIX`と`OUTPUT_NAME`は排他的です。どちらか一方だけを使用してください。`OUTPUT_NAME`が設定されている場合、`OUTPUT_PREFIX`は無視されます。完全なパスとファイル名を同時に指定するには、`OUTPUT`を使用します。
```
make MACHINE=DEFAULT_8C_1SFP OUTPUT=/tmp/firmware/my-switch.bin
```
`OUTPUT`に独自のパスを指定した場合、`output/rtlplayground.bin`は変更されません。既定のビルドだけがこのシンボリックリンクを更新し、インストーラーはこれを使用します。上書き指定がない場合のイメージは`output/<machine>/rtlplayground-v<version>-<git>-<machine>.bin`です。`BUILDDIR`によって、中間オブジェクトとツールの出力先を指定できます。

> [!TIP]
> config.txt（後述）に設定パラメーターを記述すると、スイッチの初回起動時から正しいIP設定を使用できます。

これでファームウェアイメージをビルドできるはずです。

IMSProgで扱いやすいよう、生成されるイメージの拡張子は`.img`ではなく`.bin`です。

既定の出力先は`output/<machine>/rtlplayground-v<version>-<git>-<machine>.bin`です。例：
```
rtlplayground-v0.1.0-12c98ba-dirty-LIANGUO_ZX_SWTGW215AS.bin
```

> [!CAUTION]
> このイメージは、チップへ直接書き込む方法、またはRTLPlaygroundインターフェースのファームウェア更新機能から使用できます。

## (2) 管理機能付きの純正ファームウェア機器向けにビルド（Webアップグレード）

管理機能付きスイッチは、専用のアップグレードイメージを使って既存の純正ファームウェアから更新できます。最初に、(1)のチップ直接書き込み用ファームウェアをビルドする必要があります。

その後、次を実行します。

```
cd installer
make 
```
イメージは`installer/output/rtlplayground_oem_upgrade.bin`に保存されます。

> [!CAUTION]
> このイメージは、純正OEMファームウェアのWebインターフェースによるファームウェア更新にのみ使用してください。すでにRTLPlaygroundファームウェアを使用している場合、このイメージは不要です。純正OEMファームウェアへ戻さない限り、この専用ファームウェアを書き込むのは一度だけです。今後のRTLPlayground更新は(1)だけで行えます。

コンパイル時のコンソール出力例：

```
RTLPlayground/installer$ make
mkdir -p output
gcc updatebuilder.c -o output/updatebuilder
../toolchain/sdcc-3390765201/bin/sdas8051 -plosgff -o output/crtstart.rel crtstart.asm
../toolchain/sdcc-3390765201/bin/sdcc -mmcs51 --code-loc 0x1000 -o output/installer.rel -c installer.c
../toolchain/sdcc-3390765201/bin/sdcc -mmcs51 -Wl-bHOME=0x1100 -Wl-r -o output/rtlinstaller.ihx output/crtstart.rel output/installer.rel
./output/updatebuilder -i output/rtlinstaller.ihx -o output/rtlplayground_oem_upgrade.bin ../output/rtlplayground.bin
Input file size: 524288
Bytes read: 524288
EOF
Payload sum 1 is: 0x25100
Payload sum 2 is: 0x25100
Payload sum with header is: 0x264ec
Payload sum is: 0xf8fe94
Header checksum is: 0x5a1
```

## (3) Ghidraによるサンドボックス利用（任意）

Ghidraでイメージを調査したり、実際のスイッチハードウェアへ書き込んだりできます。Ghidraを使用する場合は、[Ghidra用イメージ](doc/ghidra.md)を参照してください。

## (4) Webインターフェースによるインストール（ソフトウェア方式）

管理機能付きスイッチ（純正OEMファームウェアまたはRTLPlaygroundファームウェア）は、Webインターフェースから更新できます。管理機能なしスイッチはこの方法では書き込みできません（(5)を参照）。

「Firmware update」タブを開き、適切なファイルを選択します。

> [!IMPORTANT]
> すでにRTLPlaygroundを実行している機器では、`output/<machine>/rtlplayground-v<version>-<git>-<machine>.bin`をアップロードしてください。既定出力設定でビルドした場合は、同じイメージを指す`output/rtlplayground.bin`も使用できます。
> 純正OEMファームウェアの機器では、`installer/output/rtlplayground_oem_upgrade.bin`をアップロードしてください。

> [!CAUTION]
> 書き込み前に、対象機器がmachine種別と一致することを再確認してください。
> RTLPlaygroundを導入する前に、純正ファームウェアのバックアップを必ず作成してください。

多くの純正ファームウェアには、自身のイメージをダウンロードする手段がありません。お使いの機器にその手段がなく、ベンダーも公開していない場合、唯一のバックアップ方法はインストール前にSPIクランプでダンプを取得することです（(5)を参照）。

最後に「Upload File」ボタンを押せば完了です。


## (5) ROMへの直接書き込み（ハードウェア方式。復旧する唯一の方法でもある）

ROMチップの容量が十分であれば、この手順が管理機能なしスイッチへ書き込む唯一の方法です。また、問題が発生して起動しなくなった機器を復旧する唯一の方法でもあります。

> [!IMPORTANT]
> 基板上のROMチップへ直接書き込むにはSOIC-8クリップが必要です。代わりにフラッシュチップを取り外し、SOICアダプターへ取り付けることもできます。
> チップへ直接書き込む場合は、`output/<machine>/rtlplayground-v<version>-<git>-<machine>.bin`を使用してください。

> [!CAUTION]
> スイッチのケースを開けるため、保証は無効になります。

- スイッチの電源を取り外します。
- スイッチを開けます。
- フラッシュチップへクリップを取り付けます（赤い線がピン1側。ピン1には点の印があります）。
- フラッシュプログラマーのUSBを接続します。スイッチの電源LEDが点灯するはずです。点灯しない場合は配線を確認してください。
- GNDと3.3Vを入れ違えても、通常はスイッチが破損することはありません。慌てずに確認してください。
- IMSProg、Flashrom、その他のプログラマーでチップを検出します。
- **既存ファームウェアのバックアップ（ダンプ）を必ず作成してください。**
- **ROMを消去してください。**
- IMSProgへファームウェアを読み込みます。
- ROMチップへ書き込みます。
- ROMチップからクリップを取り外します。
- 作業完了です。初回起動できます。

## (6) シリアルインターフェースの接続（任意）

すべての機器にあるUARTポートへシリアルケーブルを接続できます。設定は8N1、115200ボーで使用してください。

## (7) 電源投入

スイッチへ電源を入れると、いくつかの初期化処理が行われ、シリアルインターフェースを接続していれば最小限のコンソールが利用できます。コンソールの説明はソースコード`rtlplayground.c`にあります。

## (8) Webインターフェース

コンパイル前に`config.txt`でIPアドレスを指定していない場合、Webインターフェースには[既定の192.168.10.247](http://192.168.10.247)からアクセスできます。

> [!TIP]
> 既定のパスワードは`1234`です。

## (9) コマンドライン

コマンドラインは非常に簡素で、主にテスト用途です。以下は使用例を含む起動ログです。
```
Detecting CPU
RTL8373 detected
Starting up...
  Flash controller

NIC reset
rtl8372_init called

RTL837X_REG_SDS_MODES: 0x00000bed

phy_config_8224 called

phy_config_8224 done

rtl8224_phy_enable called

rtl8224_phy_enable done

rtl8372_init done

A minimal prompt to explore the RTL8372:

CPU detected: RTL8373
Clock register: 0x00001101
Register 0x7b20/RTL837X_REG_SDS_MODES: 0x00000bed
Verifying PHY settings:

 Port   State   Link    TxGood          TxBad           RxGood          RxBad
1       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
2       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
3       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
4       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
5       On      2.5G    0x00000008      0x00000000      0x00000000      0x00000000
6       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
7       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
8       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
9       NO SFP  Down    0x00000000      0x00000000      0x00000000      0x00000000

> port 5 1g
  CMD: port 5 1g
PORT 04 1G

> stat
  CMD: stat
 Port   State   Link    TxGood          TxBad           RxGood          RxBad
1       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
2       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
3       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
4       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
5       On      1000M   0x00000035      0x00000000      0x00000017      0x00000000
6       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
7       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
8       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
9       NO SFP  Down    0x00000000      0x00000000      0x00000000      0x00000000

>
<SFP-RX OK>

<MODULE INSERTED>  Rate: 67  Encoding: 01
Lightron Inc.   WSPXG-ES3LC-IHA 0000

> stat
  CMD: stat
 Port   State   Link    TxGood          TxBad           RxGood          RxBad
1       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
2       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
3       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
4       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
5       On      1000M   0x00000065      0x00000000      0x0000003b      0x00000000
6       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
7       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
8       On      Down    0x00000000      0x00000000      0x00000000      0x00000000
9       SFP OK  10G     0x00000000      0x00000000      0x0000001c      0x00000000

> sfp
  CMD: sfp
Rate: 67  Encoding: 01
Lightron Inc.   WSPXG-ES3LC-IHA 0000
```

## (10) 詳細設定

コンソールモードを使わずに、スイッチをより詳細に設定できます。

コンパイル時に、ファームウェアのbinを生成する前に`config.txt`へ直接設定を書くことができます。

```
nano config.txt
```

書き込み後に設定を変更する場合は、「System」タブを開き、「Startup Configuration」を探してください。

<img width="1673" height="978" alt="ADVANCED SETTINGS" src="doc/images/advanced_settings.png" />

```
ip xxx.xxx.xxx.xxx      = スイッチのIPアドレス
gw yyy.yyy.yyy.yyy      = ゲートウェイのIPアドレス
netmask zzz.zzz.zzz.zzz = スイッチのネットワークマスク
port x name xxx         = ポート番号xの名前をxxxに設定
port z 1g               = ポートzの速度を1Gに設定
igmp on/off             = IGMPをオンまたはオフにする
session xxxx            = Webセッションのタイムアウト（秒、既定値: 3600）
```
[続きは今後追加予定]

お楽しみください！

## (11) フロントエンド開発用HTTPシミュレーター

シミュレーターは`tools`内の`./httpd_sim.py`として利用できます。既定ではカレントディレクトリの内容を配信するため、最も簡単な実行方法は次のとおりです。
```
cd ./html
../tools/httpd_sim.py
```
シミュレーターはhttp://127.0.0.1:8081で利用できます。

次のコマンドラインオプションを使用できます。
```
usage: httpd_sim.py [-h] [--machine MACHINE] [--port PORT] [--bindaddr BINDADDR] [--verbose]

options:
  -h, --help           show this help message and exit
  --machine MACHINE    path to machine.c or .h file to parse (optional)
  --port PORT          port to bind to (default 8081)
  --bindaddr BINDADDR  address to bind (default 127.0.0.1)
  --verbose            enable verbose output
```

machineファイルの解析は、まだ実験的な機能です。

## (12) その他の文書

以下の文書では、RTL837x SoCの特定機能について詳しく説明しています。

- [新しい機器の追加](doc/adding-a-device.md)
- [RTL8372/3の機能対応](doc/hardware.md)
- [CPUポート](doc/CpuPort.md)
- [L2ラーニング](doc/l2.md)
- [IGMP（IP-MCストリーミング）](doc/igmp.md)
- [SFP+ポート](doc/sfp.md)
- [トランキング（ポートアグリゲーション）](doc/link_aggregation.md)
- [LACP（802.3adリンクアグリゲーション）](doc/lacp.md)
- [VLAN](doc/vlan.md)
- [ストームコントロール](doc/storm_control.md)
- [改造とフラッシュ交換](doc/mods.md)
- [内部RAMとスタック](doc/internal-ram.md)


## (13) 謝辞

本プロジェクトは、以下で開発されたものをフォーク、改変したものです。
素晴らしいオリジナルプロジェクトに感謝します。

オリジナルのリポジトリ: https://github.com/RTLPlayground/firmware

