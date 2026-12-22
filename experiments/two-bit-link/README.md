# Dreamcast背面端子の2ビット転送実験

2026-12-22に、無改造のDreamcastとRP2040 Picoの間で、背面端子の2本をデータ線、1本をクロック線として使う独自同期通信を実機確認しました。PCとの接続には[既存のESP32 Wi-Fi中継](../wifi-av/README.md)を使います。音声付き全編再生やリモートデスクトップが完成したことを意味しません。

## 配線

Dreamcast 4番RXD2→Pico GP16（データ上位）、5番TXD2→GP17（ローダーと結果通知用UART）、6番RTS2→GP18（Dreamcastからのクロック）、7番CTS2→GP19（データ下位）、8番GND→GND。ESP32とPicoのSPI配線は[Wi-Fi映像実験](../wifi-av/README.md#ハードウェア)と同じです。Dreamcast本体と基板の電源を切って配線し、信号は3.3Vにします。6番と7番は短絡しません。

PicoのPIOは2ビットを同時に出力し、DreamcastがRTS2を切り替えるたびに次の組を出します。各バイトは2ビット×4組に加え、同期用に捨てる1組を含みます。最初にはプリアンブルも送ります。UARTの初期化後、Dreamcastが受信準備を出してから2048バイト以下のバーストを送ります。

## 実測

| 試験 | 内容 | 結果 |
| --- | --- | --- |
| 物理リンク1回目 | 1024バイト×1024、全ブロックCRC32照合 | ペイロード1,020,370 B/秒、CRC不一致0、受信落ち0 |
| 物理リンク2回目 | 同条件で独立実行 | ペイロード1,020,341 B/秒、CRC不一致0、受信落ち0 |
| 6thPV冒頭8秒、映像のみ | 160×120 RGB332/LZ4を640×480へ4倍表示 | 50フレーム/8.265秒＝**6.05fps**、30入力フレーム省略、全表示フレームCRC一致 |
| 6thPV、事前転送音声付き | 16kHz PCM8モノラルをDreamcast RAMへ転送 | 2試験で23・25フレームまで進み、その後Dreamcast側が次の準備信号を出さず停止。音声付きの継続再生は未確認 |

6thPVの映像のみの試験では、Picoの物理バーストは1,034,006 B/秒でしたが、平均フレーム転送には160msを要しました。Wi-Fi/SPIの要求と準備信号確認を各2048バイトごとに行う現行ホストの待ち時間が効いています。1MB/秒を映像アプリ全体の速度と解釈しないでください。音声付き試験の録画には音声信号がありましたが、停止原因は未特定です。

数値の機器固有情報を除いた記録は[results.json](results.json)にあります。

この実験の動画素材、録画、個人のUSB識別情報、Wi-Fi認証情報はリポジトリに含めません。実機で使ったバイナリは`dist/`と`SHA256SUMS`にあります。音声付きAV受信版の最新SRECは停止を解消していません。試験後、Dreamcastの電源は切りました。

## ビルドと実行

Picoは`pico/`をPico SDK 2.3.1でビルドできます。これまでの[Wi-Fi映像実験用Picoファーム](../wifi-av/README.md)とは別のUF2です。ESP32は同実験の`esp32/spi_link`を使用しました。Picoのソースはビルドできましたが、今回の再ビルドUF2は実機使用バイナリとバイト一致しません。実機使用版は`dist/pico_esp_link.uf2`です。

Dreamcast用の2つの`receiver.c`はSH-ELF GCC 13.2.0でビルドしました。起動コード、画面コード、リンカースクリプトは[Wi-Fi映像実験のDreamcast側](../wifi-av/dreamcast/)と共用します。`dreamcast/bench`は`-O2`、`dreamcast/av`は`-O3`を指定します。前者は実機使用SRECとロードされる全バイトが一致し、後者も配布SRECと一致しました。それぞれのディレクトリ内で実行します。

```sh
sh-elf-gcc -m4-single-only -ml -O2 -ffreestanding -fno-builtin -fomit-frame-pointer -nostdlib -Wl,-T,../../../wifi-av/dreamcast/dc_spi.ld ../../../wifi-av/dreamcast/start.s ../../../wifi-av/dreamcast/video.s receiver.c -lgcc -o receiver.elf
sh-elf-objcopy -O srec receiver.elf receiver.srec
```

Python依存は[Wi-Fi映像実験のrequirements.txt](../wifi-av/requirements.txt)を使います。実機のESP32 USBポートとMACを確認し、Dreamcastを起動CDの`dcload-serial / idle...`にしてから実行します。サンプルのMACは自分の機器の値に置き換えます。

```sh
python experiments/two-bit-link/host/bench.py --esp-port COM5 --esp-mac aa:bb:cc:dd:ee:ff --blocks 1024
python experiments/two-bit-link/host/play.py --esp-port COM5 --esp-mac aa:bb:cc:dd:ee:ff --video-rgb24 media/video.rgb24 --duration 8 --video-only
```

`video.rgb24`は160×120のRGB24生フレームを10fpsで並べたものです。`--capture-dir`でFC Capture互換の録画ディレクトリを渡せます。音声付きは`--audio-pcm8`で16kHz符号付きPCM8モノラルを渡しますが、上記の停止が残る実験版です。ベンチ受信版はそのままでは常駐ローダーへ戻らないため、試験後の戻し方は実機側の状態を確認してください。

`video.s`は[dcload-serial由来のGPLv2コード](../wifi-av/third_party/README.md)です。この実験のDreamcast受信コードもGPL-2.0-or-laterです。その他の自作コードはリポジトリのMITライセンスに従います。
