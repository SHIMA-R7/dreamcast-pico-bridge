# Dreamcast Wi-Fi 映像・音声実験

既存のGD-ROM吸い出しとは別の実験です。PCで用意した映像を Wi-Fi → ESP32 → SPI → Pico → Dreamcast背面シリアル端子へ送り、Dreamcastの画面に表示します。音声は再生前にDreamcast RAMへ転送し、AICAから出します。Dreamcast本体の改造、BBA、SDカードは使いません。

## 実機で確認した範囲

2026-12-21に約103.7秒の動画を全編再生・録画しました。元映像の上下黒帯と左右を切って160×120 RGB332にし、Dreamcastの640×480画面へ4倍表示しています。従来の無圧縮差分では525フレーム（平均5.05fps）でした。LZ4ブロック圧縮版では780フレーム（平均7.51fps、約1.49倍）を表示し、10fpsの入力から256フレームを時間追従のため省略しました。全表示フレームのCRC32と連番が一致し、DreamcastのUARTエラー・オーバーランとPicoの受信欠落は0でした。音声は16kHz・符号付き8bit・モノラルで、LZ4版の録画でも5–15秒、50–60秒、90–100秒の各区間に信号を確認しました。音声補充の確認間隔は最大0.62秒で、32KiBリングの半分を再生する約1.02秒以内です。LZ4高圧縮の30秒試験は269フレーム（平均8.88fps）でした。

これは**事前に用意した動画・音声の再生**です。PCデスクトップのリアルタイム取得、PC音声のライブ送信、コントローラー入力返送はまだ実装していません。動画や録画ファイルはリポジトリに含めません。

## ハードウェア

- MIL-CDで `dcload-serial 1.0.6` を起動できるDreamcast
- オリジナルのRaspberry Pi Pico（RP2040）、通常のESP32開発ボード（実機はESP32-D0WD-V3 / CP2102）
- 両基板それぞれのUSB給電、共通GND、Dreamcastの映像・音声出力

Dreamcast端子の番号は[既存の配線図](../../../docs/HARDWARE.md)と現物で照合してください。両基板とDreamcastをOFFにして配線します。信号は3.3Vです。

| Dreamcast | Pico | 用途 |
| --- | --- | --- |
| 4 RX2 | GP16（物理21） | Pico → Dreamcast UART |
| 5 TX2 | GP17（物理22） | Dreamcast → Pico UART |
| 6 RTS | GP18（物理24） | 配線済みでも現行ファームでは未使用 |
| 7 CTS | GP19（物理25） | UART時LOW |
| 8 GND | GND（物理23） | 共通GND |

| ESP32 GPIO | Pico | 用途 |
| --- | --- | --- |
| 18 | GP10（物理14） | SPIクロック |
| 23 | GP12（物理16） | ESP32 → Pico データ |
| 19 | GP11（物理15） | Pico → ESP32 データ |
| 27 | GP13（物理17） | CS |
| 25 | GP14（物理19） | READY |
| GND | GND（物理18） | 共通GND |

電源線同士は接続しません。Dreamcast端子の6–7番も短絡しません。このPico UF2はGD-ROM吸い出し用の `dist/uart_bridge.uf2` とは別物です。

## ビルドと準備

`dist/pico_esp_link.uf2` と `dist/receiver.srec` は実機で使ったビルドです。[SHA-256](dist/SHA256SUMS)も記載しました。ソースから作る場合はPico SDK 2.3.1、SH-ELF GCC 13.2.0を使用しました。

```powershell
cmake -S experiments/wifi-av/pico -B experiments/wifi-av/build/pico -G Ninja -DPICO_SDK_PATH=<pico-sdk>
cmake --build experiments/wifi-av/build/pico
```

Dreamcastプログラムは `dreamcast/` 内で次のようにビルドできます。`video.s` の出典とライセンスは[third_party](third_party/README.md)に記載しています。

```powershell
sh-elf-gcc -m4-single-only -ml -O3 -ffreestanding -fno-builtin -fomit-frame-pointer -nostdlib -Wl,-T,dc_spi.ld start.s video.s receiver.c -lgcc -o receiver.elf
sh-elf-objcopy -O srec receiver.elf receiver.srec
```

ESP32はArduino-ESP32 3.3.12、ボード `esp32:esp32:esp32` で `esp32/spi_link/` をビルドしました。Wi-Fi接続情報はファームに埋め込まず、ESP32のNVS名前空間 `dc_remote` の `ssid` と `password` を読みます。[一度だけ使う設定スケッチ](esp32/provision_wifi/provision_wifi.ino)をUSBシリアルで実行し、その後 `spi_link` を書き込んでください。設定スケッチはSSIDやパスワードを表示・ソース保存しません。書き込み先のESP32をUSB識別情報で確かめてください。

```powershell
arduino-cli compile --fqbn esp32:esp32:esp32 experiments/wifi-av/esp32/spi_link
```

## 自分の動画で再生する

Python 3.10以降と `pip install -r experiments/wifi-av/requirements.txt` が必要です。映像は**160×120、RGB24、10fpsの生データ**、音声は**16kHz、符号付きPCM8、モノラルの生データ**にします。映像の上下に黒帯が焼き込まれている場合は、その領域を先に切ってください。次は今回の1920×1080素材に使った切り取り値の例です。

```powershell
ffmpeg -i INPUT.mp4 -vf "crop=1080:810:420:135,scale=160:120,fps=10" -pix_fmt rgb24 -f rawvideo media/video.rgb24
ffmpeg -i INPUT.mp4 -vn -ac 1 -ar 16000 -c:a pcm_s8 -f s8 media/audio.s8
```

`media` フォルダーは先に作成してください。

音声は最大110秒分を事前転送できます。使用するESP32のUSBポートとWi-Fi MACを自分の機器から確認し、Dreamcastを起動CDで `idle...` にしてください。ホストはUSB側のCP2102識別と、ESP32自身のMAC、Wi-Fi接続先のMAC応答を確認します。`--capture-dir` はFC Capture互換の `capture-command.txt` / `capture-status.json` がある場合だけ指定します。省略してもDreamcast上では再生します。

```powershell
python experiments/wifi-av/host/play_dc_fullscreen_audio.py --esp-port COM5 --esp-mac "aa:bb:cc:dd:ee:ff" --video-rgb24 media/video.rgb24 --audio-pcm8 media/audio.s8 --lz4 --lz4-level 9
```

最初の実行ではRAMプログラムを全バイト読み戻し確認し、音声もCRC32で確認してから再生します。短い試験には `--duration 8` を付けます。同じDreamcastのRAMプログラムで再生し直す場合は、直前のレポートにある `end_dc_frame` を指定します。

```powershell
python experiments/wifi-av/host/play_dc_fullscreen_audio.py --esp-port COM5 --esp-mac "aa:bb:cc:dd:ee:ff" --video-rgb24 media/video.rgb24 --audio-pcm8 media/audio.s8 --running --reuse-audio --start-frame 780 --lz4 --lz4-level 9
```

レポートは `experiments/wifi-av/out/` に保存します。音声補充はPCから約0.4秒ごとの確認コマンドで行い、映像受信中のG2転送を避けています。受信やCRCの不一致時は自動再送しません。音声だけを確認する場合は `host/probe_dc_audio.py` を使用できます。

上のMACとフレーム番号は例です。自分のESP32のMACと直前のレポートの `end_dc_frame` に置き換えてください。COM番号も環境に合わせます。録画連携を使う場合は `--capture-dir` で状態・命令ファイルのあるフォルダーを指定します。`--lz4-level 0` は高速圧縮、`9` はより小さいパケットを生成します。映像のCRC32はDreamcastで展開した後の全画面を照合します。

## 電源を切らずに受信版を入れ替える

現行の受信版は `RET4` コマンドで音声を止め、起動CDの常駐 `dcload-serial` へ戻れます。新しいCDは不要です。古い受信版には `RET4` がないため、最初の導入だけ起動CDで `idle...` へ再起動してください。その後は、次の `reload` がローダーへの復帰、SRECの全バイト読み戻し、実行まで行います。

```powershell
python experiments/wifi-av/host/hot_reload.py install --esp-port COM5 --esp-mac "aa:bb:cc:dd:ee:ff"
python experiments/wifi-av/host/hot_reload.py reload --esp-port COM5 --esp-mac "aa:bb:cc:dd:ee:ff"
```

`install` は `idle...` からの初回導入用です。`reload` はこの版が実行中の場合に使います。別のビルドを試すときは `--srec` でファイルを指定します。`return` だけならローダーで停止します。いずれも通信や読み戻しが失敗した場合は自動再送しません。実機では音声再生後を含め、電源操作なしの復帰・再転送を確認しました。
