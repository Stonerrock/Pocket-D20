#pragma once

typedef enum {
    GPIO_NUM_0 = 0,
} gpio_num_t;

int gpio_get_level(gpio_num_t gpio_num);
