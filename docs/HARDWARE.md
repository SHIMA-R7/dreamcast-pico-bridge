# 配線とモード切替

対象はRP2040版のオリジナルPicoです。Pico W、RP2350、他のボードへの移植は実機未確認です。`board.h` に別ボード向け定義が残っていますが、SPI側はGP16/17/19を直接使います。

端子番号はDreamcastシリアル端子の信号名に対応します。RX2はDreamcastの受信、TX2はDreamcastの送信です。筐体側とプラグ側では見る向きが逆になります。配線表の番号を、使用するコネクターの資料・導通と照合してください。

| DC端子 | DC信号 | 使用 |
| --- | --- | --- |
| 1 | +5V | 未接続 |
| 2 | SCK | 未接続 |
| 3 | GND | この構成では未使用（8を使用） |
| 4 | RX2 | Pico GP16へ |
| 5 | TX2 | Pico GP17へ |
| 6 | RTS | 未接続。7とのショートを外す |
| 7 | CTS | Pico GP19へ |
| 8 | GND | Pico GNDへ |
| 9 | RESET | 未接続 |
| 10 | +3.3V | 未接続 |

起動直後、GP16/17はUART0、GP19はLOW出力です。PCからデータポートへ `P` を送った後、制御ポートで `SPI ARM` を受けると、PicoはUARTを停止し、GP19を入力へ切り替え、READYをLOWにします。DreamcastはREADYがLOWになったことを確認してからCTSをクロック出力に切り替えます。双方が同時にCTSを出力しない順序です。

SPI中はGP17でMSBからデータを取り込み、GP19の立ち上がりでPIOがサンプリングします。DMAが受信可能なときだけGP16 READYをHIGHにします。2つの65556バイトバッファーを交互に使い、USB出力中に次のフレームを受けます。フレームごとにREADY LOWを最低50µs挟みます。

電源を切って配線すること、6–7ショートを外すこと、GPIOに5Vを加えないことが必要です。給電やCOM番号を別のボードから流用しないでください。画面の帯だけで通信成功を判断せず、ホストのCRC・連番・COMPLETEを確認します。

端子番号の参照: [dreamcast.wiki Serial interface](https://dreamcast.wiki/Serial_interface)。GPIO制御の参照: SH7750 Hardware ManualのSCSPTR2、KallistiOSの`hardware/scif-spi.c`。SCK2に対応すると推測してDC端子2をクロックに使った構成ではありません。
