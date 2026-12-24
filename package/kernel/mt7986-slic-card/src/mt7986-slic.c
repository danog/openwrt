// SPDX-License-Identifier: GPL-2.0
/*
 * mt7986-slic.c -- ALSA SoC card for the Zyxel EX5601-T0's phone port (FXS).
 *
 * The Si3228x ProSLIC (SPI1 CS0, driven from userspace through spidev) exchanges its voice
 * samples with the MT7986 AFE over ETDM5 as 8 kHz PCM. The ProSLIC is a "codec" Linux doesn't
 * need to know about: the DAI link uses ASoC's dummy codec, and the MT7986 is clock master
 * (BCLK + FSYNC). With 16-bit samples the ETDM pads the frame to 2 slots, so BCLK is
 * 8000 * 2 * 16 = 256 kHz, one of the PCLK rates the ProSLIC accepts (it locks its PLL to PCLK:
 * the stream must be running while the SLIC is initialised and in use).
 *
 * Based on mt7986-wm8960.c (MediaTek, GPL-2.0). The board's device tree has no sound node, so
 * this module creates its own platform device and finds the AFE by its compatible string.
 *
 * After loading, the AFE interconnect has to be switched on once (amixer):
 *   O124 I032_Switch, O125 I033_Switch  (DL1 -> ETDM out)
 *   O018 I150_Switch, O019 I151_Switch  (ETDM in -> UL1)
 */

#include <linux/bitfield.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <sound/soc.h>

/* MT7986 AFE ETDM5 (mt7986-reg.h): frame channel count, written by the AFE driver in hw_params. */
#define ETDM_IN5_CON0		0x13f0
#define ETDM_OUT5_CON0		0x1570
#define ETDM_CH_NUM_MASK	GENMASK(27, 23)

/*
 * Defaults are Zyxel's stock settings (GPL release, mt79xx-si3218x.c + patch 033): DSP_A,
 * inverted bit clock, 8 slots of 16 bits = PCLK 1.024 MHz. The ProSLIC needs PCLK between
 * 512 kHz and 8.192 MHz (Si3228x datasheet 5.2); mainline's ETDM caps the frame at 2 slots
 * (256 kHz at 8 kHz/16 bit), so the slot count is raised after hw_params (prepare).
 */
static unsigned int dai_format = SND_SOC_DAIFMT_DSP_A;
module_param(dai_format, uint, 0444);
MODULE_PARM_DESC(dai_format, "PCM framing: 4 = DSP_A (default, data 1 BCLK after FSYNC), 5 = DSP_B");

static bool bclk_inv = true;
module_param(bclk_inv, bool, 0444);
MODULE_PARM_DESC(bclk_inv, "Invert the bit clock (IB_NF, default as Zyxel)");

static unsigned int slots = 8;
module_param(slots, uint, 0444);
MODULE_PARM_DESC(slots, "ETDM slots per frame (2..16, default 8: 8 * 16 bit * 8 kHz = 1.024 MHz)");

static int slic_be_prepare(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *cpu = snd_soc_rtd_to_cpu(rtd, 0);
	struct regmap *map = dev_get_regmap(cpu->dev, NULL);
	unsigned int val;

	if (!map)
		return -ENODEV;
	if (slots < 2 || slots > 16)
		return -EINVAL;
	val = FIELD_PREP(ETDM_CH_NUM_MASK, slots - 1);
	regmap_update_bits(map, ETDM_OUT5_CON0, ETDM_CH_NUM_MASK, val);
	regmap_update_bits(map, ETDM_IN5_CON0, ETDM_CH_NUM_MASK, val);
	return 0;
}

static const struct snd_soc_ops slic_be_ops = {
	.prepare = slic_be_prepare,
};

SND_SOC_DAILINK_DEFS(playback,
	DAILINK_COMP_ARRAY(COMP_CPU("DL1")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(capture,
	DAILINK_COMP_ARRAY(COMP_CPU("UL1")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(slic,
	DAILINK_COMP_ARRAY(COMP_CPU("ETDM")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

static struct snd_soc_dai_link slic_dai_links[] = {
	/* FE */
	{
		.name = "slic-playback",
		.stream_name = "slic-playback",
		.trigger = {SND_SOC_DPCM_TRIGGER_POST, SND_SOC_DPCM_TRIGGER_POST},
		.dynamic = 1,
		.dpcm_playback = 1,
		SND_SOC_DAILINK_REG(playback),
	},
	{
		.name = "slic-capture",
		.stream_name = "slic-capture",
		.trigger = {SND_SOC_DPCM_TRIGGER_POST, SND_SOC_DPCM_TRIGGER_POST},
		.dynamic = 1,
		.dpcm_capture = 1,
		SND_SOC_DAILINK_REG(capture),
	},
	/* BE: the ProSLIC's PCM bus. MT7986 is clock master (codec = consumer). */
	{
		.name = "slic-pcm",
		.no_pcm = 1,
		.ops = &slic_be_ops,
		.dpcm_playback = 1,
		.dpcm_capture = 1,
		SND_SOC_DAILINK_REG(slic),
	},
};

static struct snd_soc_card slic_card = {
	.name = "mt7986-slic",
	.owner = THIS_MODULE,
	.dai_link = slic_dai_links,
	.num_links = ARRAY_SIZE(slic_dai_links),
};

static int slic_card_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = &slic_card;
	struct snd_soc_dai_link *dai_link;
	struct device_node *afe;
	int i, ret;

	afe = of_find_compatible_node(NULL, NULL, "mediatek,mt7986-afe");
	if (!afe)
		return dev_err_probe(&pdev->dev, -ENODEV, "no mediatek,mt7986-afe node\n");

	slic_dai_links[2].dai_fmt = (dai_format & SND_SOC_DAIFMT_FORMAT_MASK) |
		(bclk_inv ? SND_SOC_DAIFMT_IB_NF : SND_SOC_DAIFMT_NB_NF) | SND_SOC_DAIFMT_CBC_CFC;

	card->dev = &pdev->dev;
	for_each_card_prelinks(card, i, dai_link)
		dai_link->platforms->of_node = afe;

	ret = devm_snd_soc_register_card(&pdev->dev, card);
	of_node_put(afe);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "registering the card failed\n");
	return 0;
}

static struct platform_driver slic_card_driver = {
	.driver = { .name = "mt7986-slic-card" },
	.probe = slic_card_probe,
};

static struct platform_device *slic_card_dev;

static int __init slic_card_init(void)
{
	int ret = platform_driver_register(&slic_card_driver);

	if (ret)
		return ret;
	slic_card_dev = platform_device_register_simple("mt7986-slic-card", -1, NULL, 0);
	if (IS_ERR(slic_card_dev)) {
		platform_driver_unregister(&slic_card_driver);
		return PTR_ERR(slic_card_dev);
	}
	return 0;
}

static void __exit slic_card_exit(void)
{
	platform_device_unregister(slic_card_dev);
	platform_driver_unregister(&slic_card_driver);
}

module_init(slic_card_init);
module_exit(slic_card_exit);

MODULE_DESCRIPTION("MT7986 ETDM <-> Si3228x ProSLIC PCM card (Zyxel EX5601-T0 FXS)");
MODULE_LICENSE("GPL");
