#!/bin/sh
# Test tách hẹn giờ AWU trên máy tính với nhiều tần số LSI (128kHz chia thẳng theo ms, các tần số lẻ dùng nhánh dự phòng)
set -e
cd "$(dirname "$0")"
for lsi in 128000 120000 125000 123000 112345 109000 32768; do
    gcc -std=c11 -O2 -Wall -Wextra -Istub -I../../src -DPOWER_LSI_FREQUENCY_HZ=${lsi}UL test_split.c -o /tmp/power_test_split
    /tmp/power_test_split
done
