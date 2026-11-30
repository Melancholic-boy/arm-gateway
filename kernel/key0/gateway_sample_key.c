#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

struct sample_key {
	struct gpio_desc *gpio;
	struct input_dev *input;
	struct delayed_work debounce;
	int irq;
};

static void sample_key_report(struct work_struct *work)
{
	struct sample_key *key = container_of(work, struct sample_key, debounce.work);
	int pressed = gpiod_get_value_cansleep(key->gpio);

	if (pressed >= 0) {
		input_report_key(key->input, KEY_VOLUMEDOWN, pressed);
		input_sync(key->input);
	}
}

static irqreturn_t sample_key_edge(int irq, void *data)
{
	struct sample_key *key = data;

	mod_delayed_work(system_wq, &key->debounce, msecs_to_jiffies(20));
	return IRQ_HANDLED;
}

static int sample_key_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sample_key *key;
	int error;

	key = devm_kzalloc(dev, sizeof(*key), GFP_KERNEL);
	if (!key)
		return -ENOMEM;
	key->gpio = devm_gpiod_get(dev, NULL, GPIOD_IN);
	if (IS_ERR(key->gpio))
		return PTR_ERR(key->gpio);
	key->irq = gpiod_to_irq(key->gpio);
	if (key->irq < 0)
		return key->irq;
	key->input = devm_input_allocate_device(dev);
	if (!key->input)
		return -ENOMEM;
	key->input->name = "Gateway Sample Key";
	key->input->id.bustype = BUS_HOST;
	input_set_capability(key->input, EV_KEY, KEY_VOLUMEDOWN);
	error = input_register_device(key->input);
	if (error)
		return error;

	INIT_DELAYED_WORK(&key->debounce, sample_key_report);
	platform_set_drvdata(pdev, key);
	return devm_request_irq(dev, key->irq, sample_key_edge,
				IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
				dev_name(dev), key);
}

static int sample_key_remove(struct platform_device *pdev)
{
	struct sample_key *key = platform_get_drvdata(pdev);

	/* Wait for any edge handler before cancelling its delayed report. */
	devm_free_irq(&pdev->dev, key->irq, key);
	cancel_delayed_work_sync(&key->debounce);
	return 0;
}

static const struct of_device_id sample_key_match[] = {
	{ .compatible = "gateway,sample-key" },
	{ }
};
MODULE_DEVICE_TABLE(of, sample_key_match);

static struct platform_driver sample_key_driver = {
	.probe = sample_key_probe,
	.remove = sample_key_remove,
	.driver = {
		.name = "gateway-sample-key",
		.of_match_table = sample_key_match,
	},
};
module_platform_driver(sample_key_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("i.MX6ULL gateway sampling key with GPIO edge debounce");
