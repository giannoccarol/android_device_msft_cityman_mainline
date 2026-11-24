#!/usr/bin/env -S PYTHONPATH=../../../tools/extract-utils python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Source: a stock OnePlus 2 dump, or the proprietary/ directory of a
# OnePlus 2 vendor repo (e.g. github.com/dvg987/vendor_oneplus_oneplus2).
#

from extract_utils.main import (
    ExtractUtils,
    ExtractUtilsModule,
)

module = ExtractUtilsModule(
    'oneplus2_mainline',
    'oneplus',
)

if __name__ == '__main__':
    utils = ExtractUtils.device(module)
    utils.run()
