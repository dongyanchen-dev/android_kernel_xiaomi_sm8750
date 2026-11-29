#!/usr/bin/env python3
"""
apply-audio-bt-fixes-2026-11-29.py

把 2026-11-29 这一轮验证过的三个源码改动应用到内核树（幂等，可重复运行）：

  1) drivers/bluetooth/hci_qca.c
     WCN7860 去掉 QCA_CAP_HFP_HW_OFFLOAD —— 不这样做 SCO 会走 QCA 私有的
     非 HCI 数据通路（I2S/SLIMbus 直连 DSP），Linux 侧拿不到音频，打开
     录音立刻 ENXIO（"无此实体"）。去掉后 SCO 走标准 HCI，耳机麦克风可用。

  2) arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano-desktop.dts
     sound 节点补 audio-routing：把 VA DMIC0..3 接到 vdd-micb supply。
     上游 glymur-crd.dtsi 就是这么写的；缺了 DAPM 不给 DMIC 上电。

  3) sound/soc/qcom/qdsp6/q6apm-dai.c / q6apm-lpass-dais.c
     在 capture 失败路径加 dev_err（PCMDBG 前缀）。上游这条路径直接
     `return ret`，不打日志，排查 EIO 时看不到任何信息。

用法：
    python3 tools/apply-audio-bt-fixes-2026-11-29.py /path/to/linux-tree
"""
import re
import sys
import os

NL = "\\" + "n"   # 在 Python 字符串里生成 C 源码的反斜杠 n


def patch_hci_qca(root):
    p = os.path.join(root, "drivers/bluetooth/hci_qca.c")
    src = open(p).read()
    m = re.search(r"(qca_soc_data_wcn7860[^{]*\{)(.*?)(\n\};)", src, re.S)
    if not m:
        return "SKIP: 找不到 qca_soc_data_wcn7860"
    block = m.group(2)
    if "QCA_CAP_HFP_HW_OFFLOAD" not in block:
        return "OK(已应用): hci_qca WCN7860 已无边 HFP_HW_OFFLOAD"
    new = block.replace(
        "QCA_CAP_WIDEBAND_SPEECH | QCA_CAP_VALID_LE_STATES |\n\t\t\tQCA_CAP_HFP_HW_OFFLOAD,",
        "QCA_CAP_WIDEBAND_SPEECH | QCA_CAP_VALID_LE_STATES, /* HFP offload disabled: SCO over HCI */",
    )
    if new == block:
        new = re.sub(r"\s*\|\s*QCA_CAP_HFP_HW_OFFLOAD\s*,", ",", block, count=1)
    open(p, "w").write(src[:m.start(2)] + new + src[m.end(2):])
    return "PATCHED: hci_qca WCN7860 去掉 HFP_HW_OFFLOAD"


def patch_dts(root):
    p = os.path.join(root, "arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano-desktop.dts")
    src = open(p).read()
    if '"VA DMIC0", "vdd-micb"' in src:
        return "OK(已应用): DTS audio-routing 已存在"
    anchor = '\t\tpinctrl-0 = <&sec_tdm_default>;\n\t\tpinctrl-names = "default";\n'
    add = (
        anchor
        + "\n\t\t/*\n"
          "\t\t * 板载 DMIC 走 VA macro：必须把 DMIC ADC 接到 vdd-micb supply，\n"
          "\t\t * 否则 DAPM 不给它上电 -> VA_MCLK 不开 -> DMIC 无时钟 -> 采不到数据。\n"
          "\t\t * 参考上游 glymur-crd.dtsi。\n"
          "\t\t */\n"
          '\t\taudio-routing = "VA DMIC0", "vdd-micb",\n'
          '\t\t\t\t"VA DMIC1", "vdd-micb",\n'
          '\t\t\t\t"VA DMIC2", "vdd-micb",\n'
          '\t\t\t\t"VA DMIC3", "vdd-micb";\n'
    )
    if anchor not in src:
        return "FAIL: DTS 里找不到 sound 节点锚点"
    open(p, "w").write(src.replace(anchor, add, 1))
    return "PATCHED: DTS 增加 VA DMIC -> vdd-micb 路由"


def patch_q6apm_dai(root):
    p = os.path.join(root, "sound/soc/qcom/qdsp6/q6apm-dai.c")
    src = open(p).read()
    if "PCMDBG" in src:
        return "OK(已应用): q6apm-dai 已有 PCMDBG 日志"
    old = '\t\t\tret = q6apm_graph_start(prtd->graph);\n\t\t\tif (ret)\n\t\t\t\treturn ret;\n'
    new = (
        '\t\t\tdev_info(component->dev, "PCMDBG capture START: push_pull=%d periods=%d' + NL + '",\n'
        '\t\t\t\t q6apm_is_graph_in_push_pull_mode(prtd->graph), runtime->periods);\n'
        '\t\t\tret = q6apm_graph_start(prtd->graph);\n'
        '\t\t\tif (ret) {\n'
        '\t\t\t\tdev_err(component->dev, "PCMDBG capture graph_start FAILED %d' + NL + '", ret);\n'
        '\t\t\t\treturn ret;\n'
        '\t\t\t}\n'
    )
    if old not in src:
        return "SKIP: q6apm-dai 找不到 graph_start 片段"
    src = src.replace(old, new, 1)

    old2 = '\t\t\t\t\tret = q6apm_read(prtd->graph);\n\t\t\t\t\tif (ret < 0)\n\t\t\t\t\t\treturn ret;\n'
    new2 = (
        '\t\t\t\t\tret = q6apm_read(prtd->graph);\n'
        '\t\t\t\t\tif (ret < 0) {\n'
        '\t\t\t\t\t\tdev_err(component->dev, "PCMDBG capture read FAILED %d (period %d)' + NL + '", ret, i);\n'
        '\t\t\t\t\t\treturn ret;\n'
        '\t\t\t\t\t}\n'
    )
    if old2 in src:
        src = src.replace(old2, new2, 1)
    open(p, "w").write(src)
    return "PATCHED: q6apm-dai 增加 capture 失败日志"


def patch_q6apm_lpass_dais(root):
    p = os.path.join(root, "sound/soc/qcom/qdsp6/q6apm-lpass-dais.c")
    src = open(p).read()
    if "PCMDBG" in src:
        return "OK(已应用): q6apm-lpass-dais 已有 PCMDBG 日志"
    old = ("static int q6apm_lpass_dai_trigger(struct snd_pcm_substream *substream, int cmd,\n"
           "\t\t\t\t   struct snd_soc_dai *dai)\n{\n"
           "\tstruct q6apm_lpass_dai_data *dai_data = dev_get_drvdata(dai->dev);\n"
           "\tint ret = 0;\n")
    new = (old
           + ("\tdev_info(dai->dev, \"PCMDBG BE trigger id=%d cmd=%d stream=%d graph=%px" + NL + "\",\n"
              "\t\t dai->id, cmd, substream->stream, dai_data->graph[dai->id]);\n"))
    if old in src:
        src = src.replace(old, new, 1)

    old2 = ("static int q6apm_lpass_dai_prepare(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)\n{\n"
            "\tstruct q6apm_lpass_dai_data *dai_data = dev_get_drvdata(dai->dev);\n")
    new2 = (old2
            + ("\tdev_info(dai->dev, \"PCMDBG BE prepare id=%d stream=%d" + NL + "\", dai->id, substream->stream);\n"))
    if old2 in src:
        src = src.replace(old2, new2, 1)

    open(p, "w").write(src)
    return "PATCHED: q6apm-lpass-dais 增加 BE 日志"


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    print("内核树:", os.path.abspath(root))
    for fn in (patch_hci_qca, patch_dts, patch_q6apm_dai, patch_q6apm_lpass_dais):
        print(" -", fn(root))


if __name__ == "__main__":
    main()
