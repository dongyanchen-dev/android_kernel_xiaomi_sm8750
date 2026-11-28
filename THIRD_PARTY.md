# 第三方来源与许可

本分支只包含内核构建所需的补丁、设备树参考与打包脚本。

| 组件 | 来源 | 许可 |
|---|---|---|
| 内核基线 | [yzddmr6/linux-sm8750](https://github.com/yzddmr6/linux-sm8750)，`sm8750/v7.4-dev`，commit `1c21cb9895d69c1c5e83ceae68952fedf522644a` | GPL-2.0-only |
| Piano MSM GPU 回收补丁 | [yzddmr6/xiaomipad-8pro-mainline](https://github.com/yzddmr6/xiaomipad-8pro-mainline)，原作者 yzddmr6，保留原 Co-Authored-By；哈希见 `kernel/patches/gpu-reclaim-fixes.json` | GPL-2.0-only |
| `reference/drivers/gpu/drm/panel/` p81 面板驱动 | 上游 linux-sm8750 / mainline 树，署名见文件头 | GPL-2.0-only |
| `kernel/dtb-inputs/*.dtb` | 本机原厂 `boot_b` / `dtbo_b` 的转储（设备真值，非代码） | 仅作参考数据 |

内核源码不随仓库提交，由 CI 或本地按上表 commit 拉取。

本仓库从 `dongyanchen-dev/piano-kali` 的内核部分单独拉出；该仓库的 Kali / KDE Plasma 用户态内容
（`vendor/panel-colorizer`、sheng 脚本等）与本仓库无关。
