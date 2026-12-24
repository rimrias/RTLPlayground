# loopdetect 差分レビュー

## 対象

- 基準: `17502307293adf9ba3c80847f810ccd1b509fdae`
- レビュー対象: `bb8111ddd4d2594332bf868902ae52be47bfa3d4` (`loopdetect`)
- 比較範囲:
  `17502307293adf9ba3c80847f810ccd1b509fdae..bb8111ddd4d2594332bf868902ae52be47bfa3d4`
- 対象ファイル: 55 files、実装・CLI・Web UI・STP・DHCPD・ビルド配置・テストを確認

## 指摘事項

### 1. [高] DHCPD の一括初期化が 8051 上で途中までしか実行されない

`dhcpd.c` の `dhcpd_clear_all()` と `dhcpd_init()` は、それぞれ約 608 byte と
640 byte の領域を `memset` へ渡す。一方、ファームウェア独自 `memset` の長さ引数は
`uint8_t` だったため、SDCC は長さを 8bit に切り捨てる。

- `dhcpd_clear_all()`: 608 byte が 96 byte として処理される
- `dhcpd_init()`: 640 byte が 128 byte として処理される

その結果、停止、プール変更、再起動時に高位側のリースが残留するほか、
`dhcpd_state.conn` が初期化前の値を保持し得る。

修正:

- `dhcpd` ブランチ: `c061dc8d01d3981246e3b60fe0fafdcd1d7795c2`
- `memset` の長さを `uint16_t` に変更
- `dhcpd_init()` 後に state 全体と 32 個のリースが空になる回帰テストを追加

この修正を `loopdetect` に取り込むまで、`loopdetect` 単独には元の問題が残る。

### 2. [高] `/dhcpd.json` が TCP 出力バッファを超えて書き込む

`send_dhcpd()` は 32 個すべてのリースを無条件に `outbuf` へ出力していた。
最長値の組み合わせでは、HTTP ヘッダ込みで約 3,121 byte になるが、当時の
`TCP_OUTBUF_SIZE` は 2,500 byte だった。オーバーフロー先には HTTP 状態
(`entry`, `slen` など) が隣接するため、全リース占有時にレスポンス破損や誤動作に
つながる。

修正:

- `dhcpd` ブランチ: `c061dc8d01d3981246e3b60fe0fafdcd1d7795c2`
- `TCP_OUTBUF_SIZE` を 3,200 byte に拡張
- 32 個をすべて最大長で出力し、バッファ内に収まり、有効な JSON になるテストを追加
- HORACO HC-SWTG124AS の完全リンクと `imagebuilder` で XRAM/バンク上限内を確認

この修正を `loopdetect` に取り込むまで、`loopdetect` 単独には元の問題が残る。

### 3. [中] バックエンド切替失敗時に旧ループ検出が無効化されたままになる

> 更新: loopdetect は後続変更で ASIC RLDP/RLPP 専用となり、software
> backend と `loop_set_backend()` は削除された。この節はレビュー当時の
> 差分に対する履歴として残している。

`loop_set_backend()` は旧バックエンドを無効化してから遮断状態を解除する。
遮断解除が失敗すると、そのまま `false` を返し、以前の有効状態を復元していなかった。
例えば ASIC RLDP で SFP が遮断されている場合、SFP の PHY Admin 切替を使う解除処理は
必ず失敗するため、切替コマンド自体が拒否されながら他のポートもループ未保護になる。

修正:

- `loopdetect` ブランチ: `82474abc22c41006d6ca4130fe01ce9e78785063`
- 遮断解除、レジスタ、送信マスクのいずれかの確認に失敗した場合、旧バックエンドを再有効化
- 新バックエンドの最終有効化に失敗した場合も、ASIC 制御を解除して旧バックエンドへ復帰
- SFP 遮断中の切替失敗後も ASIC RLDP/RLPP の両方が有効なことを回帰テストで確認

## 検証

- `test_loop`: `loop tests passed`
- `test_dhcpd`: `DHCPD tests passed`
- `test_page_json`: `52 checks, 0 failed`
- SDCC 4.5.0 で HORACO HC-SWTG124AS の完全リンク、CRC 生成、`imagebuilder` を確認
- `dhcpd` 修正後 XSEG: 18,280 / 49,151 byte
- `loopdetect` 修正後 XSEG: 17,626 / 49,151 byte
- 修正後の BANK 1〜4 はすべて `imagebuilder` の物理バンク上限内

## 指摘から除外した項目

`second_counter` が XDATA の残存値から始まる可能性は検討したが、SDCC 起動処理が
`main()` の前に XSEG をゼロクリアするため、不具合ではない。
`__sdcc_external_startup()` は 0 を返し、通常の XDATA 初期化が継続する。

## レビュー結論

差分から高優先度 2 件、中優先度 1 件の実不具合を確認した。各指摘は責務に応じて
`dhcpd` と `loopdetect` の各ブランチで修正済み。文言、フォーマットのみの差異や
スタイル上の指摘は含めていない。
