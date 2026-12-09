# 初始 USB CDC Bootloader (24 KiB UBOOT) 刷入教程

本教程用于在 **首次刷机**（板子仍为原厂出厂 Bootloader、尚未具备 USB CDC 1200 bps 免按键刷机能力）时，通过芯片 **Mask ROM USB BOT** 模式，向 SPI NOR Flash `0x000000 .. 0x006000` 写入开源社区维护的 **48 MHz 低温版 USB CDC 24 KiB Bootloader**（`bootloader/boot24k_new.bin`）。

刷入完成后，原厂 Bank 1（`0x006000 .. 0x346000`）会被完整保留作为救生艇，后续自制固件只需通过 `pio run -t upload` 刷入 Bank 2（`0x346000`）即可。

---

## 1. 仓库内相关文件

| 文件 | 大小 | 说明 |
| :--- | :--- | :--- |
| `bootloader/pc0_high.bin` | 40 B | 独立 `PC0` 拉高锁存供电代码（SHA256：`8384753b32b0f09cb11b52e3c0a1ef11e2c12855dd245ae769933384c191a8c6`），用于 `jlrunner.py` 直接加载执行 |
| `bootloader/boot24k_new.bin` | 24,576 B | 48 MHz 无 SDRAM 低温版 USB CDC 24 KiB Bootloader（SHA256：`f8c5a3e494412fd47f60fdefc683c741d6389f06820b23efdd18d6d8708c2757`，含 `isd_config.ini`：`SPI=2_1_0_0`、`RESET=PB01_08_0`） |
| `bootloader/pc0_spi_stub.bin` | 1,910 B | 实验性开源 SPI0 RPC stub（源码 `tools/open_spi_rpc/stub.c`，**写 Flash 功能 WIP**） |

---

## 2. 硬件准备与安全注意

1. **保持锂电池连接**：小度 PCB 上 `PC0` 为电源锁存控制脚，且充电芯片在无电池时可能引起 `vbat` 波动，刷机过程建议接好锂电池与 USB 数据线。
2. **禁止覆盖尾部保留区**：`0x7FE000 .. 0x800000` 存放原厂校准与 `key_mac`，切勿整片擦除或写入该区域。
3. **只覆盖前 24 KiB**：`bootloader/boot24k_new.bin` 长度恰好为 `24576` B（6 个 4 KiB 扇区，`0x000000 .. 0x006000`），写入时不会改动 `0x006000` 之后的原厂 Bank 1。

---

## 3. 进入 Mask ROM 模式

断电后通过硬件方式让 AC791N (WL82) 进入 Mask ROM，使电脑枚举出杰理 USB 大容量设备（`VID=0x4C4A, PID=0x8057`，产品名 `UBOOT1.00`）。

确认设备已被识别：

```sh
python3 tools/open_spi_rpc/jldevfind.py
```

---

## 4. 使用 `jl-uboot-tool` 刷入（已实机验证）

以下命令在 `jl-uboot-tool` 目录执行（已配置 `wl82loader.bin`），将 `<REPO>` 替换为你的 `platform-ac79` 路径：

1. **用 `jlrunner.py` 加载执行 `pc0_high.bin` 拉高 `PC0` 锁存供电**（WL82 Mask ROM 内存写入须加 `--encrypt`）：

```sh
python3 jlrunner.py --encrypt 0x01c10000 <REPO>/bootloader/pc0_high.bin
```

2. **用 `jluboottool.py` 备份原厂 8 MiB Flash（强烈建议）**：

```sh
python3 jluboottool.py "read 0x0 0x800000 backup_8m.bin"
```

3. **用 `jluboottool.py` 写入 `boot24k_new.bin` 到 `0x0`**：

```sh
python3 jluboottool.py "write 0x0 <REPO>/bootloader/boot24k_new.bin"
```

> 也可以直接运行 `python3 jluboottool.py` 进入 `=>JL:` 交互终端后，依次执行 `read 0x0 0x800000 backup_8m.bin` 和 `write 0x0 <REPO>/bootloader/boot24k_new.bin`。备份文件 `backup_8m.bin` 已被 `.gitignore` 忽略，请勿提交到 Git。

### 关于 `tools/open_spi_rpc/`（WIP）

本仓库附带的 `tools/open_spi_rpc/`（配合 `bootloader/pc0_spi_stub.bin`）是用于替代闭源 `wl82loader.bin` 的实验性开源工具，**目前写 Flash 功能尚未完成（WIP），请勿用于刷写**；当前仅可用于设备探测与只读调试（`jldevfind.py` / `jl_open_flash.py --hold-pc0 id` / `read`）。

---

## 5. 验证新 Bootloader 并刷入 Bank 2 固件

1. **断开 USB 并重新上电**，同时按住以下任一按键进入新 USB CDC Bootloader：
   - 关机按住 `K6`、`K9` 或 `K6+K9` 上电，听到电脑枚举后松手；或
   - 长按电源键 `K11` **1.5–2 秒**后松手（严禁按超过 8 秒，否则触发 `PB01_08_0` 硬件复位）。
2. 电脑应枚举出 USB CDC 串口设备（`VID=0x4C4A, PID=0x4156`，macOS 下通常为 `/dev/cu.usbmodemWL8200011`）。
3. 之后只需编译并刷入 Bank 2 开源固件（应用态支持 1200 bps 自动免按键切入 Bootloader）：

```sh
pio run -t upload
```

---

## 6. 切回原厂 Bank 1 固件（救生艇）

如需随时恢复原厂小度系统，只需在 `jl-uboot-tool` 中擦除 Bank 2 首扇区 `0x346000`（长度 `0x1000`），重启后 Bootloader 会自动引导 `0x006000` 处的原厂 Bank 1：

```sh
python3 jluboottool.py "erase 0x346000 0x1000"
```
