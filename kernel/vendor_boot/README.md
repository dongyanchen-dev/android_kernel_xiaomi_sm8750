# 已知可启动的 `vendor_boot` 载荷

`piano-vendor-boot-1.0.payload` 是从 2026-11-18 起一直能启动的那份 `vendor_boot_b`
（分区 sha256 `b10ac27121a2a81f…`）里剥出来的**原始载荷**，大小 1,142,784 字节，
载荷 sha256 `7ccf0cd268c58074…`。

## 里面是什么

| 部分 | 值 |
|---|---|
| header | vendor_boot v4，cmdline 为空 |
| vendor ramdisk | 969,147 字节 gzip cpio —— 极简 initramfs：`init` + `busybox` + `/newroot`，负责挂 `linux_rootfs` 并切根（也就是根目录那个 `boot-log.txt` 的来源） |
| DTB | 162,410 字节，sha256 `1539cbeac43b0dcd…`（参考项目发布包里那份，`board-id <0 0>` / 单条 `msm-id`） |

## 为什么单独存在这里

CI 的 `kernel.yml` 会自己拼一份 `vendor_boot.img`（我们 `dtb-prepared/piano-boot.dtb`
+ 44 字节空 ramdisk）。那份**没有在真机上验证过**；2026-11-23 把它刷进 `vendor_boot_b`
之后，连本来能启动的 `boot_b` 也起不来了（详见
[docs/boot-dtb-identity.md](../../docs/boot-dtb-identity.md)）。

所以：**换内核不要动 vendor_boot**。只有确实要换 DTB 时，才用这里这份已知可启动的载荷，
经 `scripts/build-vendor-boot.sh` 补到 96 MB 并加 AVB 哈希尾，再刷。

```bash
bash scripts/build-vendor-boot.sh            # 产出 out/vendor_boot-known-good.img
fastboot flash vendor_boot out/vendor_boot-known-good.img   # 仅在你确实要换 DTB 时
```

整分区 sha256 会因 avbtool 每次生成新 salt 而变，不能当判据；判据是**载荷 sha256**（`7ccf0cd2…`）和 header 里的 DTB/ramdisk 字段。
