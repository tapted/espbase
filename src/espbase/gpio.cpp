#include "espbase/gpio.hpp"

EspResult<> GpioPin::configure(GpioConfig config) const {
  gpio_config_t io_conf = {
      .pin_bit_mask = (1ULL << pin_),
      .mode = config.mode,
      .pull_up_en = (config.pull == GPIO_PULLUP_ONLY || config.pull == GPIO_PULLUP_PULLDOWN)
                        ? GPIO_PULLUP_ENABLE
                        : GPIO_PULLUP_DISABLE,
      .pull_down_en = (config.pull == GPIO_PULLDOWN_ONLY || config.pull == GPIO_PULLUP_PULLDOWN)
                          ? GPIO_PULLDOWN_ENABLE
                          : GPIO_PULLDOWN_DISABLE,
      .intr_type = config.intr,
  };
  return gpio_config(&io_conf);
}

EspResult<> GpioIsr::attach_raw(Config config, gpio_isr_t handler, void* arg) {
  if (!handler) return ESP_ERR_INVALID_ARG;
  detach();

  // Configure pin with interrupts disabled so no edge fires before the handler is registered.
  if (EspError err = pin_.configure(
          {.mode = config.mode, .pull = config.pull, .intr = GPIO_INTR_DISABLE})) {
    return err;
  }

  return attach_existing_raw(config.intr, handler, arg, config.isr_flags, config.start_enabled);
}

EspResult<> GpioIsr::attach_existing_raw(gpio_int_type_t intr, gpio_isr_t handler, void* arg,
                                         int isr_flags, bool start_enabled) {
  if (!handler) return ESP_ERR_INVALID_ARG;
  detach();

  // Try adding the handler first; only install the global ISR service if it isn't installed yet
  // (avoids ESP-IDF error log spam when another component already installed it).
  esp_err_t err = gpio_isr_handler_add(pin_.num(), handler, arg);
  if (err == ESP_ERR_INVALID_STATE) {
    err = gpio_install_isr_service(isr_flags);
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
      err = gpio_isr_handler_add(pin_.num(), handler, arg);
    }
  }
  if (err != ESP_OK) return err;

  attached_ = true;

  // gpio_isr_handler_add() enables the pin interrupt internally. When start_enabled is false,
  // mask it before setting intr_type so no edge can slip through.
  if (!start_enabled) {
    if (EspError dis_err = pin_.disable_intr()) {
      detach();
      return dis_err;
    }
  }

  if (EspError intr_err = pin_.set_intr_type(intr)) {
    detach();
    return intr_err;
  }

  return ESP_OK;
}

void GpioIsr::detach() {
  if (attached_) {
    gpio_isr_handler_remove(pin_.num());
    attached_ = false;
  }
}
