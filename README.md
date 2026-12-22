# Dreamcast Pico Bridge

Raspberry Pi Pico（RP2040）を使い、Dreamcastのシリアル端子からGD-ROMをPCへ保存する実験プロジェクトです。起動時は57,600bpsのUARTでRAMプログラムを転送し、取得時はSH-4のGPIO出力とPicoのPIO/DMAによる同期通信へ切り替えます。SDカードやブロードバンドアダプターは使いません。

シェンムー本編3枚とパスポートの実ディスクで取得を確認しました。取得データはGDIとトラックファイルにし、通信CRC、保存後の再読、TOC、ISO構造、音声境界を検証します。実測・失敗と修正・未確認事項は[検証結果](docs/RESULTS.md)に記載しています。

ESP32とPicoを使った[Wi-Fi映像・音声再生の実験](experiments/wifi-av/README.md)も追加しました。Dreamcast上で約104秒の動画を全画面再生し、LZ4圧縮で平均7.51fpsを確認しました。電源操作なしの受信プログラム入れ替え、配線、ビルドと再生手順も記載しています。

[背面端子の2ビット転送実験](experiments/two-bit-link/README.md)ではPico→Dreamcastの物理区間で約1.02MB/秒を2回のCRC照合で確認しました。6thPVの冒頭8秒は映像のみ平均6.05fpsで表示できました。音声を重ねた試験は途中で停止しており、継続再生は未確認です。

## 用意するもの

- Dreamcastと、自分で用意したdcload-serial起動CD（実機試験は1.0.6）。MIL-CD起動可能な本体が必要です。
- オリジナルのRaspberry Pi Pico（RP2040）とUSBデータケーブル。
- Dreamcastシリアル端子への接続部品と4本の配線。
- Python 3.10以降、`pip install -r requirements.txt`。ホスト側はWindowsで実機確認済みです。
- 保存容量。1枚の取得は約1GB、原取得と検証版の両方を残します。異なるファイルシステムへのコピーでは追加の空き容量が必要です。

## 配線

**Dreamcastの電源を切り、PicoのUSBも抜いてから配線します。** Dreamcast端子の番号は[配線と動作](docs/HARDWARE.md)を参照してください。端子を見る向きで左右が逆になるため、番号を現物と照合してください。

| Dreamcast端子 | Pico GPIO | Pico物理ピン | 用途 |
| --- | --- | --- | --- |
| 4 RX2 | GP16 | 21 | UART TX → 取得時READY |
| 5 TX2 | GP17 | 22 | UART RX → 取得時データ入力 |
| 7 CTS | GP19 | 25 | UART時LOW → 取得時クロック入力 |
| 8 GND | GND | 23 | 共通GND |

従来ケーブルの**6–7番ショートは外します**。6 RTSは未接続、2 SCKも使用しません。1の5V、10の3.3V、9 RESETは接続しません。PicoはUSBから給電します。このファームのSPI配線は上のGPIOに固定です。

## 実行手順

1. DreamcastをOFFにしたまま、PicoをBOOTSELモードでUSB接続し、[dist/uart_bridge.uf2](dist/uart_bridge.uf2)をコピーします。これは今回の実機試験で使用したファームです。
2. Picoを通常起動し、Dreamcastを起動CDで `dcload-serial 1.0.6 / idle...` にします。
3. `python -m serial.tools.list_ports -v` で2つのCDCポートを特定します。データ側がCDC0、制御側がCDC1です。実機試験のCOM4/COM3は一例で、環境によって変わります。制御側の `STATUS\n` への返答は `UART\n` です。RAMプログラム実行後はデータ側へ確認用の `V` 等を送らないでください。
4. リポジトリ直下からRAMプログラムを転送します。全転送データを実機RAMから読み戻して照合した後に実行します。

   ```powershell
   python host/upload.py --data-port COM4
   ```

5. **電源を入れたまま**、ディスクの回転が止まったことを確認してから、起動CDを取得対象のGD-ROMへ交換し、蓋を閉めます。RAMプログラムは開始合図を待っています。
6. 未使用の保存先を指定して取得します。取得開始後は他のターミナル等からCOMポートを開かないでください。

   ```powershell
   python host/receive.py --data-port COM4 --control-port COM3 --output dumps/disc1
   ```

   ディスクの取り違えを防ぐ場合は `--expect-volume SHENMUE_DISC1` のように期待するISOラベルを追加できます。既定の45分は緊急停止用の上限で、所要時間を保証する値ではありません。

7. `COMPLETE` が表示されたら、`dumps/disc1/verified/disc.gdi` を使用します。**GDIだけでなくverifiedフォルダー全体を保管**してください。原取得、追加境界読み、検証根拠も保存先に残ります。完了時にはドライブ停止コマンドの成功を確認し、本体を停止待ちにします。

次のディスクでは、DreamcastをOFF → PicoのUSBを抜き差し → 起動CDでidleに戻すところから繰り返します。`SPI STOP` 後のUART復帰は実装していません。

取得途中で止まった場合は `failure.txt` と原取得を残してください。通信は自動再送・自動再開をしません。全受信が完了し境界の最終化だけが止まった場合は、修正版で `python host/finalize.py dumps/disc1` とすると、COMポートに触れず全原取得を再照合して最終化できます。既存のverifiedは上書きしません。

## エミュレーターでの利用

RetroArchのFlycastコアで `verified/disc.gdi` を読み込めます。実機から取得したBIOSを使う場合は、利用環境の `system/dc/dc_boot.bin` に配置してください。本編の複数ディスクは相対パスのM3Uでまとめ、パスポートは別の起動項目にしました。今回の実機BIOSで本編Disc 1とパスポートのタイトル画面を確認しています。全ディスクのゲーム進行や実ゲーム内ディスク交換は未テストです。

本体のBIOS 2MiBとflash 128KiBを読み出すコードも `host/dump_firmware.py` に含めています。**RAMプログラムの転送・実行前のdcload idle**で使用し、各領域を2回読み、ブロックXOR・2回の一致・保存後の再読を検証します。PicoもUART状態が必要です。取得後はUART速度を57,600bpsへ戻します。速度切替や読出しが失敗した場合は本体とPicoをリセットしてやり直します。

```powershell
python host/dump_firmware.py --data-port COM4 --control-port COM3 --output dumps/console-firmware
```

元の実機試験では1,562,500bpsで両領域の2回取得・照合を32.260秒で完了しました。公開用に引数化した版での再取得は未実施です。BIOSやflashの取得内容は公開しません。

## ビルド・検証

- [ビルド手順](docs/BUILD.md)
- [通信・検証方式](docs/PROTOCOL.md)
- [実測結果と制約](docs/RESULTS.md)

```powershell
python -m unittest discover -s tests -v
```

公開用にCOM番号・保存先を引数化したホストツールは、オフライン試験と実取得原本による再検証を行っています。公開用CLIを使った新たな実機取得はまだ行っていません。Dreamcast側ソースと配布SREC、Pico側ソースと配布UF2は実機試験で使ったものです（ビルド設定のパスは公開用に変更）。

## ライセンスと出典

本プロジェクトの追加コードは、[Wi-Fi映像・音声実験のDreamcast側](experiments/wifi-av/third_party/README.md)と[2ビット転送実験のDreamcast側](experiments/two-bit-link/README.md)を除きMITライセンスです。これらの部分はdcload-serial由来のGPLv2コードと組み合わせています。PicoのUART/USB部分は[Noltari/pico-uart-bridge](https://github.com/Noltari/pico-uart-bridge)に基づき、元の著作権表示を保持しています。配布UF2が利用するPico SDK等の通知は[third_party](third_party/)にまとめています。

dcload-serialは別途用意する[KallistiOS/dcload-serial](https://github.com/KallistiOS/dcload-serial)です。ゲームイメージ、BIOS、フラッシュ、起動CDイメージ、映像・音声の取得データはこのリポジトリに含みません。
