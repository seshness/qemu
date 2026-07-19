/*
 * IT8951 e-paper timing controller
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_IT8951_H
#define HW_DISPLAY_IT8951_H

#include "hw/ssi/ssi.h"

#define TYPE_IT8951 "it8951"
OBJECT_DECLARE_SIMPLE_TYPE(IT8951State, IT8951)

#define IT8951_GPIO_RESET  "reset"
#define IT8951_GPIO_POWER  "power"
#define IT8951_GPIO_ENABLE "enable"
#define IT8951_GPIO_HRDY   "hrdy"

#endif
