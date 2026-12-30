#pragma once

#include <stdint.h>

namespace wde {

void sys_get_local_time(
    int32_t& year,
    int32_t& month,
    int32_t& day,
    int32_t& hour,
    int32_t& minute,
    int32_t& second,
    int32_t& ms);

void sys_get_metrics(
    int32_t& cpu_pct,
    int32_t& ram_pct,
    int32_t& ram_used_mb,
    int32_t& ram_total_mb);

uint64_t sys_monotonic_ms();
void sys_sleep_ms(uint32_t ms);

int32_t sys_get_arg_count();
bool sys_get_arg_utf8(int32_t index, uint8_t* buf, uint32_t cap, uint32_t& out_len);
bool sys_get_exe_dir_utf8(uint8_t* buf, uint32_t cap, uint32_t& out_len);

bool sys_write_file_utf8(const uint8_t* path_utf8, uint32_t path_len, const uint8_t* data, uint32_t data_len);
bool sys_read_file_utf8(const uint8_t* path_utf8, uint32_t path_len, uint8_t* buf, uint32_t cap, uint32_t& out_len);
bool sys_get_state_path_utf8(uint8_t* buf, uint32_t cap, uint32_t& out_len);

}  // namespace wde
