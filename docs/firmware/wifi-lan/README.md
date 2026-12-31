# Wi-Fi 區網韌體（階段 L：驗證＋加密）

`docs/WIFI-PLAN.md` 階段 T 不通過後的備案：Stick 不經 Tailscale，直接用診所區網連到 CLINIC 的 winvoice。
由分支 `claude/wifi-lan` 以 ESP-IDF 5.5.1 編譯。韌體裡沒有任何帳號或密碼。

**安全性**：連線建立時，兩邊用「配對密碼」互相證明身分（HMAC-SHA256，雙方各出一個隨機數），
之後每一筆資料都用 AES-256-GCM 加密並驗證，方向各一把金鑰。不知道配對密碼的裝置連不進來，
也看不到或改不了錄音。**沒設配對密碼（或少於 12 個字元），Stick 和 winvoice 都不會連線。**
實機測試還沒做過，在那之前請只說測試用的句子。

| 檔案 | 位址 | SHA-256 |
|---|---|---|
| `bootloader.bin` | `0x0` | `01ff8d7066155330d2b38645cd7690d79b6081896afde4b9d7160ae7a9c1ec90` |
| `partition-table.bin` | `0x8000` | `785ee333edb7f2c544ae9c917314cde6bdc2f5189dbda21471c7adb886082f9e` |
| `voxstick.bin` | `0x10000` | `8ef2237b4a478bfbabddbb39253d42aa7c1f6a78cbd730ff14c91493bc0df867` |

> **2026-12-31 更正**：這個資料夾原本的 `partition-table.bin`（SHA-256 `5295e8c4…`）漏了語音筆記用的 `inbox` 分區。
> 用它刷過的 Stick，「語音筆記」一按就顯示「已滿」，「狀態」頁的待傳筆記卻是「無」。
> 修法是只補寫分區表，不用重刷韌體。`0x8000` 這一格以外的內容（Wi-Fi 設定、藍牙配對、收件匣區的資料）都不會動到：
>
> ```bat
> py -m esptool --chip esp32s3 -b 460800 write_flash 0x8000 partition-table.bin
> ```

## 刷入（Windows）

1. 先結束 winvoice（`Ctrl+Shift+F12`）。
2. Stick 接上傳輸線，按住電源鍵約 2 秒，綠燈閃爍＝下載模式。
3. 在這個資料夾執行：

```bat
py -m esptool --chip esp32s3 -b 460800 write_flash 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 voxstick.bin
```

只寫這三段，NVS（Wi-Fi 設定、藍牙配對）和語音筆記收件匣都不會被清掉。
刷完拔線，按住電源約 6 秒關機，再按兩下電源開機。

## 設定與測試

1. **電腦端裝套件**：`py -m pip install cryptography`
2. **產生配對密碼**（會印出 20 個英數字，抄下來，等一下兩邊都要填）：
   `py -c "import secrets;print(secrets.token_hex(10))"`
3. **`winvoice.ini`**：在 `[winvoice]` 底下加一行 `wifi_key = <剛才那 20 個字>`。
   `wifi_allow` 預設已經包含 `192.168.0.0/16`，不用改（想更嚴可以改成 `192.168.1.0/24`）。全檔每個設定只能有一行。
4. **防火牆**（系統管理員命令提示字元，一次就好）：
   `netsh advfirewall firewall add rule name="winvoice lan" dir=in action=allow protocol=TCP localport=47100 remoteip=192.168.1.0/24`
5. 在 `C:\winvoice` 執行 `py winvoice.py --wifi-test`，先放著。
6. **Stick 設定**：選單進第三格「Wi-Fi 聽寫」，因為還沒有配對密碼，會進設定模式，畫面顯示 `OHMYSTICK-xxxx` 和 16 個字元的熱點密碼（分兩行、每行 8 個，直接把兩行接起來輸入；只用 `CEFHJKMNPTWX3479` 這 16 種字元，不會有易混字）。
   手機連上，瀏覽 `http://192.168.4.1`：
   - Wi-Fi 名稱、密碼：診所 Wi-Fi（密碼留空 = 沿用已存的）
   - 配對密碼：第 2 步那 20 個字
   - 電腦的區網位址：`192.168.1.199`
   - 埠號：`47100`
   按「儲存並重新開機」。Stage T 留下的 Tailscale auth key 會在這時從 Stick 裡刪掉。
7. 重開後進「Wi-Fi 聽寫」。畫面依序：連線中（Wi-Fi）→ 未連線（找電腦）→ 可錄音，下方顯示 `LAN AES`。
   - 如果停在「未連線」且下方出現 `KEY MISMATCH`：Stick 和電腦的配對密碼不一樣，回設定頁（長按前鍵 3 秒）重填。
8. **單擊前鍵開始錄音、說話、再單擊一下停止並送出**（和 USB 聽寫的 Ctrl+F12 一樣）。Stick 平放在桌上時按前鍵不會錄音，只會嗶兩聲；電腦印出秒數、幀數、遺失數並存成 `wifi-test-<編號>.wav`，Stick 顯示「完成」。

## 回報

從進入畫面到「可錄音」花幾秒、`--wifi-test` 印出的遺失數、WAV 聽起來是否正常、放 30 分鐘有沒有斷線與電量變化。
電腦端如果印出 `refused ... did not prove it knows wifi_key`，代表密碼不符；`failed authentication` 代表資料被改過或版本不合。

## 平常聽寫

winvoice 一般模式（`py winvoice.py`）在有 `wifi_key` 時才會開網路接收；沒填就只用 USB。

## Mac 端（btmic 的網路接收）

Stick 也可以連到 Mac 的 btmic，用 Mac 上的本機 Whisper 辨識後貼到游標處，不經雲端。協定和 winvoice 完全一樣
（配對密碼互相驗證、AES-256-GCM 加密），Stick 同一時間只連一個目標，**換目標就是回設定頁改「電腦的區網位址」**。

1. **配對密碼**：寫進 `~/.btmic-wifi-key`（只放一行，至少 12 個字元），並 `chmod 600 ~/.btmic-wifi-key`。
   Stick 只存一組密碼，所以 Mac 和診所電腦要用**同一組**（想分開的話，換目標時順便改 Stick 的配對密碼）。
   沒有這個檔案（或環境變數 `BTMIC_WIFI_KEY`），btmic 不開網路接收，只走藍牙。
2. **重新建置並重啟 btmic**：`tools/btmic/build.sh`，再重啟常駐服務（`launchctl kickstart -k gui/$(id -u)/<你的 agent 名稱>`，
   或結束後重新 `run.sh`）。**注意**：沒有簽章身分（`~/.btmic-sign-id`）時是臨時簽章，輔助使用要重新授權。
3. 第一次有連線進來時，macOS 會問「是否允許 btmic 接受連入網路連線」，選**允許**。
4. 查 Mac 的區網位址：`ipconfig getifaddr en0`（Wi-Fi），填進 Stick 設定頁的「電腦的區網位址」，埠號 `47100`
   （要改埠號用環境變數 `BTMIC_WIFI_PORT`）。
5. 看 `~/.btmic.log`：`Wi-Fi receiver listening on TCP port 47100` 是已開始監聽，`Wi-Fi: stick at ... passed the pairing-key check` 是 Stick 連上了。

btmic 只接受來自本機、私有區網（10/8、172.16/12、192.168/16）和 Tailscale（100.64/10）的連線，之後還要通過配對密碼才算數。

驗證程式本身（不需要 Stick、藍牙或網路）：`btmic wifi-selftest`，會在本機回送測試握手、加密、錯誤密碼被拒、DONE 回覆。

## Mac 端的「已記下」回饋

Mac 的 btmic 也會在處理完之後告訴 Stick 結果（藍牙即時聽寫、Wi-Fi、NOTE 補傳都有；NOTE 補傳不響）。
筆數存在 `~/.btmic-count`（只有日期和數字，0600），`BTMIC_DAY_START`（預設 4）決定一天從幾點開始。
`BTMIC_STICK_PREVIEW=1` 讓 Wi-Fi 的錄音多顯示那一筆的開頭一行（小圖，8 秒後清除）；預設關閉，因為那是病歷文字。
`btmic wifi-selftest` 會一併檢查這些訊息（`BTMIC_SELFTEST_PIC=1` 會把小圖印成字元畫面）。
協定見 `docs/BT-MIC.md` 的 v1.4。
