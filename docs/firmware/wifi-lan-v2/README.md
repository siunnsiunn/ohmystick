# Wi-Fi 區網韌體 v2：「已記下」回饋

在 `wifi-lan`（驗證＋加密）之上加：錄完一筆後，電腦告訴 Stick 結果，Stick 顯示「已記下」＋「今天第 N 筆」＋提示音，
或明確顯示沒聽到、轉寫失敗、未貼上、平放靜音、未確認。藍牙的即時聽寫也一樣。協定見 `docs/BT-MIC.md` v1.4。
映像由分支 `claude/stick-ack` 以 ESP-IDF 5.5.1 編譯（`idf.py -B build-lan build`）。

| 檔案 | 位址 | SHA-256 |
|---|---|---|
| `bootloader.bin` | `0x0` | `01ff8d7066155330d2b38645cd7690d79b6081896afde4b9d7160ae7a9c1ec90`（和 wifi-lan 相同） |
| `partition-table.bin` | `0x8000` | `785ee333edb7f2c544ae9c917314cde6bdc2f5189dbda21471c7adb886082f9e`（和 wifi-lan 相同） |
| `voxstick.bin` | `0x10000` | `4855c6f3e6bb9e91bf79493f9f2dca09dc93c602072d65bed93df43f32b8b9b5` |

> **2026-12-31 更正**：這個資料夾原本的 `partition-table.bin`（SHA-256 `5295e8c4…`）漏了語音筆記用的 `inbox` 分區。
> 用它刷過的 Stick，「語音筆記」一按就顯示「已滿」，「狀態」頁的待傳筆記卻是「無」。
> 修法是只補寫分區表，不用重刷韌體。`0x8000` 這一格以外的內容（Wi-Fi 設定、藍牙配對、收件匣區的資料）都不會動到：
>
> ```bat
> py -m esptool --chip esp32s3 -b 460800 write_flash 0x8000 partition-table.bin
> ```

**還沒在實機上測過。** 順序很重要：先更新電腦端、確認舊韌體不受影響，再刷新韌體，這樣出問題比較好定位。

## 1. 先更新電腦端（Stick 還是舊韌體）

- **診所 Windows**：把新的 `tools/winvoice/winvoice.py`（和 `winvoice.example.ini` 裡新增的三個設定可不填，都有預設值）複製到 `C:\winvoice`，
  結束再重開 winvoice。先跑 `py winvoice.py --selftest`，要看到最後一行 `winvoice selftest passed`。
- **Mac**：`tools/btmic/build.sh` 重建、重啟常駐服務。沒有簽章身分（`~/.btmic-sign-id`）時輔助使用要重新授權。
  `out/btmic.app/Contents/MacOS/btmic wifi-selftest` 要看到 `wifi selftest passed`。
- 驗收：用舊韌體錄一筆，Stick 還是顯示「完成」、文字照常貼上、連線不會斷。

## 2. 刷入（Windows，在這個資料夾）

1. 先結束 winvoice（`Ctrl+Shift+F12`）。
2. Stick 接線，按住電源鍵約 2 秒，綠燈閃爍＝下載模式。
3. 執行：

```bat
py -m esptool --chip esp32s3 -b 460800 write_flash 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 voxstick.bin
```

只寫這三段，Wi-Fi 設定、配對密碼、藍牙配對和語音筆記收件匣都保留。刷完拔線，按住電源約 6 秒關機，再按兩下電源開機。

## 3. 實機驗收（逐項勾選）

- [ ] 進「Wi-Fi 聽寫」，不用重新設定就連上（畫面可錄音，下方 `LAN AES`）。
- [ ] 在 `C:\winvoice` 執行 `py winvoice.py --wifi-test --cycle`，單擊錄一小段，依序看到：
  打勾＋「已記下 今天第1筆」＋上揚音 → 「沒聽到」＋低音 → 「轉寫失敗」→ 「未貼上」→ （第 5 次不回覆：約 1 分鐘後「未確認」）→ 「已記下」＋小圖（需 `stick_preview`，沒開就沒有小圖）。
- [ ] 平放在桌上時，畫面直接顯示「平放靜音」（不用先按前鍵、不用錄音）；按前鍵嗶兩聲、不錄音。立起來後回到「可錄音」。錄到一半放平（持續約 0.5 秒）：畫面換成橘色「平放中 目前沒收音」並嗶一聲，錄音繼續（平放的那段是靜音），拿起來就恢復收音。Wi-Fi 聽寫與即時聽寫都一樣；語音筆記（NOTE）不擋平放。
- [ ] 一般模式（`py winvoice.py`）在病歷系統口述：文字貼上**之後**才出現「已記下」，筆數 +1；重開 winvoice 後數字接著算，重開 Stick 也一樣。
- [ ] 游標在桌面（沒有視窗取得焦點）時錄音 → 顯示「未貼上」，按 Ctrl+V 可以貼出文字。
- [ ] 轉寫中關掉 winvoice → 顯示「未確認」。
- [ ] 連錄兩筆、第一筆不出聲 → 第二筆的畫面出現「上一筆失敗」。
- [ ] 嗶聲後馬上（0.3 秒內）錄下一筆，用 `--wifi-test` 存下的 WAV 聽：開頭沒有怪聲、也不是整段靜音。
- [ ] Mac：藍牙即時聽寫出現「已記下」；NOTE 補傳出現「已記下」但不響；`~/.btmic-count` 只有日期和數字；`~/.btmic.log` 沒有文字內容。
- [ ] （選用）`stick_preview = true` 或 `BTMIC_STICK_PREVIEW=1`：小圖看得清楚，約 8 秒後消失，回選單沒有殘影。

## 限制

- 「已記下」代表貼上的按鍵送出去了；病歷系統若以系統管理員權限執行，Windows 可能擋掉模擬按鍵而偵測不到。
- 兩台電腦各算各的筆數，數字代表「這台電腦今天」。
- NOTE 補傳空白內容時，Stick 仍顯示「完成」。
