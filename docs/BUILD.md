# ビルド

## Picoファーム

Pico SDK 2.3.1、ARM GNU GCC 15.2.1、CMake、Ninjaでビルドしました。SDKはTinyUSBサブモジュールを含む状態で用意してください。SDK/ツールチェーンのパスは使用環境に合わせます。

```powershell
cmake -S firmware -B build/pico -G Ninja -DPICO_BOARD=pico -DCMAKE_BUILD_TYPE=Release -DPICO_SDK_PATH=/path/to/pico-sdk
cmake --build build/pico
```

ARMツールチェーンがPATHにない場合は `-DPICO_TOOLCHAIN_PATH=/path/to/arm-toolchain/bin` を指定します。picotoolとpioasmを別途インストールしている場合は `-Dpicotool_DIR=/path/to/picotool -Dpioasm_DIR=/path/to/pioasm` を指定できます。両ツールをSDKからビルドする場合、ARMクロスコンパイラーとは別にホスト用C/C++コンパイラーも必要です。Windowsでの確認には既存のpicotool/pioasmを指定しました。

出力は `build/pico/uart_bridge.uf2`。`dist/uart_bridge.uf2` は実機試験に使った既存ビルドをそのまま収録しています。再ビルド結果とのバイト単位の再現性は保証していません。

## Dreamcast RAMプログラム

SH-4向け `sh-elf-gcc` と `sh-elf-objcopy`、GNU Makeが必要です。GCC 13.2.0、`-O3 -m4-single-only -ml` で再ビルドし、ロードされる全4712バイトとエントリーアドレスが実機試験済みSRECに一致することを確認しました（S0のファイル名メタデータは比較対象外）。DreamSDK等のSH-4ツールチェーン環境で、次を実行します。KallistiOSへのリンクは不要です。

```sh
cd dreamcast
make
```

`dc_gd_integrated_v2.srec` が生成されます。ロードアドレスは0x8c010000。`host/upload.py --srec dreamcast/dc_gd_integrated_v2.srec --data-port COM4` で別ビルドを指定できます。

`dist/dc_gd_integrated_v2.srec` は実機で転送・読み戻し照合・実行した4712バイト分のプログラムです（SRECテキストのファイルサイズとは異なります）。BIOSデータは含みません。`bios.s` は実機に元々あるGD-ROM BIOSサービスを呼び出す薄いラッパーです。

## ホストツール

```powershell
python -m pip install -r requirements.txt
python -m compileall -q host
python -m unittest discover -s tests -v
```

検証にはassertも使用するため、`python -O` / `PYTHONOPTIMIZE` は使用しないでください。公開用CLIは最適化モードでの起動を拒否します。

配布物のSHA256は `dist/SHA256SUMS` を参照してください。
