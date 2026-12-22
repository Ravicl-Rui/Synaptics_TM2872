# 编译、测试与上传

## 环境与配置

使用 ESP-IDF v5.5.4 及其配套工具链。先在 ESP-IDF 终端激活环境，再进入仓库根目录。Windows 安装路径、串口号由开发者自行选择，仓库不携带本机 IDE 设置。

`sdkconfig.defaults` 固定 ESP32-S3、FreeRTOS 100Hz、默认 Flash 2MB/DIO/80MHz 等关键配置。Flash 配置是构建参数，按实际模组容量调整；PSRAM 当前不要求启用。

```sh
idf.py set-target esp32s3
idf.py menuconfig
idf.py build
idf.py -p PORT flash monitor
```

`menuconfig` 按需要使用；修改板级引脚在 `inc/config/board_config.h`，任务周期与栈在 `inc/config/app_config.h`。`idf.py` 输出的 `.bin`、`.elf`、分区和日志均在 `build/`，固件名沿用 `sample_project.bin`。

FreeRTOS 当前为100Hz：1 tick=10ms，小于10ms的毫秒值经 `pdMS_TO_TICKS` 可能变为0；任务的目标周期也不等同于实测采样率或屏幕帧率。

## 桌面回归

纯C测试覆盖触点槽位0+4、主触点释放、V-180映射、快捷栏边界、滑动转向/暂停、动画中间帧与条带缓冲边界。

GCC / Clang 环境：

```sh
mkdir -p build/host-tests
cc -std=c11 -Wall -Wextra -Iinc tests/test_touch_and_snake.c src/app/snake_game.c src/app/app_state.c -o build/host-tests/test_touch_and_snake
./build/host-tests/test_touch_and_snake
```

Windows PowerShell + 已安装的 TinyCC：

```powershell
New-Item -ItemType Directory build/host-tests -Force
tcc -Wall -Iinc tests/test_touch_and_snake.c src/app/snake_game.c src/app/app_state.c -o build/host-tests/test_touch_and_snake.exe
./build/host-tests/test_touch_and_snake.exe
```

测试直接包含触摸驱动实现以访问私有解析函数，不要额外再链接 `src/drivers/tm2872.c`。桌面测试不覆盖I²C电气、真实中断时序或实物触摸性能。

## 实物验收

1. 确认电源、地、排线方向、上拉与触摸板地址；记录启动日志中的产品ID、量程及 `clk`。
2. 在Dashboard检查V-180轴向；在Canvas验证两指同步、抬手、换槽和中央快速画线。
3. 在Snake检查转向、暂停、重开和动画；实际流畅度以实屏为准。
4. 断开/重新连接触摸板，检查状态、重连与错误统计。
5. 对接入INT的版本，额外记录INT波形、实际报告率和最长读取耗时。

## GitHub 提交

提交 README、源码、测试、docs、AGENTS.md、CMakeLists.txt、sdkconfig.defaults、.gitignore 与 .gitattributes。`sdkconfig`、`build/`、日志、临时工具、IDE本机配置和压缩包由 `.gitignore` 排除。

上传前完成 [版本检查](RELEASE_PREPARATION.md) 中的INT版本与许可确认，再选择仓库的开源许可证。需要公开构建好的固件时，可单独附到GitHub Release。
