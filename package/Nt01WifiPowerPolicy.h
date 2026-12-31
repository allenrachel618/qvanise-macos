// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared power-policy ABI between IOPMrootDomain PM settings, root-only sysctls (BootDiagExport.c),
// and board hardware drivers (battery, backlight, buttons, sleep, CPU/GPU DVFS, audio, keyboard, LED).
// Pure inline helpers are freestanding C11/C++17 safe for host unit tests.
#ifndef NT01_WIFI_POWER_POLICY_H
#define NT01_WIFI_POWER_POLICY_H

#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
#define NT01_PM_ENUM enum : uint32_t
#else
#define NT01_PM_ENUM enum
#endif

// Effective platform power mode (kern.unixnu_power_mode).
NT01_PM_ENUM {
    NT01_PM_AUTO = 0u,
    NT01_PM_LOW_POWER = 1u,
    NT01_PM_HIGH_POWER = 2u,
};

// Bitmask of IOPMrootDomain PM settings and live AC state (nt01_pm_settings_mask).
NT01_PM_ENUM {
    NT01_PM_BIT_SLEEP_ON_PWR_BTN  = (1u << 0),
    NT01_PM_BIT_WAKE_ON_CLAMSHELL = (1u << 1),
    NT01_PM_BIT_WAKE_ON_AC        = (1u << 2),
    NT01_PM_BIT_DISPLAY_DIM       = (1u << 3),
    NT01_PM_BIT_SILENT_RUNNING    = (1u << 4),
    NT01_PM_BIT_PRO_MODE          = (1u << 5),
    NT01_PM_BIT_AC_CONNECTED      = (1u << 16),
    NT01_PM_SETTINGS_DEFAULT      = NT01_PM_BIT_SLEEP_ON_PWR_BTN |
                                     NT01_PM_BIT_WAKE_ON_CLAMSHELL |
                                     NT01_PM_BIT_WAKE_ON_AC |
                                     NT01_PM_BIT_DISPLAY_DIM,
};

// Bounds for opt-in charge limit, keyboard backlight, front LED mode, and LPM backlight scaling.
NT01_PM_ENUM {
    NT01_CHARGE_LIMIT_OFF   = 0u,
    NT01_CHARGE_LIMIT_MIN   = 60u,
    NT01_CHARGE_LIMIT_MAX   = 95u,
    NT01_CHARGE_LIMIT_HYST  = 2u,
    NT01_KB_BACKLIGHT_MAX   = 100u,
    NT01_LED_MODE_AUTO      = 0u,
    NT01_LED_MODE_OFF       = 1u,
    NT01_LED_MODE_ON        = 2u,
    // KTZ8866 exponential mode: 1.003040572^(-54) ~= 0.8487 (~85% physical nits).
    // Floor matches SharkyWoA Adreno740-KMD g_PctToDbv[0] = 100 (dim-readable, never off).
    NT01_BL_LPM_EXP_STEP    = 54u,
    NT01_BL_MACOS_MIN_LEVEL = 100u,
};

#undef NT01_PM_ENUM

#if defined(NT01_POWER_POLICY_IMPL)
#define NT01_PM_WEAK
#define NT01_PM_PRESENT(sym) (1)
#else
#define NT01_PM_WEAK __attribute__((weak_import))
#define NT01_PM_PRESENT(sym) (&(sym) != 0)
#endif

// Shared atomic globals defined in Nt01PowerPolicy.cpp.
extern volatile uint32_t nt01_power_mode NT01_PM_WEAK;
extern volatile uint32_t nt01_pm_settings_mask NT01_PM_WEAK;
extern volatile uint32_t nt01_charge_limit_pct NT01_PM_WEAK;
extern volatile uint32_t nt01_kb_backlight_level NT01_PM_WEAK;
extern volatile uint32_t nt01_led_mode NT01_PM_WEAK;
// [0] stage (1 probing, 2 registered, -1 no root domain, -2 thread fail), [1] PMSetting callbacks,
// [2] userspace mode overrides, [3] AC state updates.
extern volatile int32_t nt01_power_policy_stats[4] NT01_PM_WEAK;

// Policy controller entry point and atomic mutators (Nt01PowerPolicy.cpp).
void nt01_power_policy_probe(void) NT01_PM_WEAK;
void nt01_power_policy_set_mode(uint32_t mode, int from_userspace) NT01_PM_WEAK;
void nt01_power_policy_set_ac(int connected) NT01_PM_WEAK;

// Weak-import sleep quiesce and runtime actuation hooks provided by board drivers.
void nt01_cpufreq_sleep_quiesce(void) __attribute__((weak_import));
void nt01_gpu_sleep_quiesce(void) __attribute__((weak_import));
void nt01_audio_sleep_quiesce(void) __attribute__((weak_import));
void nt01_bt_sleep_quiesce(void) __attribute__((weak_import));
void nt01_backlight_policy_refresh(void) __attribute__((weak_import));
void nt01_battery_charge_limit_refresh(void) __attribute__((weak_import));
void nt01_kb_backlight_apply(uint32_t level) __attribute__((weak_import));
void nt01_led_refresh(void) __attribute__((weak_import));
void nt01_led_probe(void) __attribute__((weak_import));

// Pure policy validation and evaluation helpers (freestanding, no global state access).
static inline bool nt01_power_mode_valid(uint32_t mode)
{
    return mode <= NT01_PM_HIGH_POWER;
}

static inline uint32_t nt01_power_setting_apply(uint32_t mask, uint32_t bit, bool enabled)
{
    return enabled ? (mask | bit) : (mask & ~bit);
}

static inline bool nt01_power_setting_enabled(uint32_t settings_mask, uint32_t bit)
{
    return (settings_mask & bit) != 0u;
}

// Effective mode: once userspace sets kern.unixnu_power_mode, that choice takes precedence;
// before any userspace override, IOPMrootDomain SilentRunning / ProMode control the mode.
static inline uint32_t nt01_power_effective_mode(uint32_t user_mode, bool user_override, uint32_t settings_mask)
{
    if (user_override) return nt01_power_mode_valid(user_mode) ? user_mode : NT01_PM_AUTO;
    if (settings_mask & NT01_PM_BIT_SILENT_RUNNING) return NT01_PM_LOW_POWER;
    if (settings_mask & NT01_PM_BIT_PRO_MODE) return NT01_PM_HIGH_POWER;
    return NT01_PM_AUTO;
}

static inline bool nt01_power_charge_limit_valid(uint32_t pct)
{
    return pct == NT01_CHARGE_LIMIT_OFF || (pct >= NT01_CHARGE_LIMIT_MIN && pct <= NT01_CHARGE_LIMIT_MAX);
}

static inline bool nt01_power_kb_backlight_valid(uint32_t level)
{
    return level <= NT01_KB_BACKLIGHT_MAX;
}

static inline bool nt01_power_led_mode_valid(uint32_t mode)
{
    return mode <= NT01_LED_MODE_ON;
}

static inline bool nt01_power_should_hold_power_btn(uint32_t settings_mask)
{
    return (settings_mask & NT01_PM_BIT_SLEEP_ON_PWR_BTN) != 0u;
}

static inline uint32_t nt01_power_lid_sleep_cfg(uint32_t saved_cfg, uint32_t armed_cfg,
                                                 uint32_t intr_enable_bit, uint32_t settings_mask)
{
    return (settings_mask & NT01_PM_BIT_WAKE_ON_CLAMSHELL) ? armed_cfg : (saved_cfg & ~intr_enable_bit);
}

// Balanced Low Power Mode backlight scaling: keeps 0 completely off, leaves Auto/HighPower unchanged,
// and in Low Power Mode scales physical output to ~85% nits monotonically without ever turning a
// non-zero level into 0. Never mutates the stored user brightness level.
static inline uint32_t nt01_backlight_lpm_scale(uint32_t level, uint32_t power_mode)
{
    if (level == 0u || power_mode != NT01_PM_LOW_POWER) return level;
    if (level <= NT01_BL_MACOS_MIN_LEVEL) return level;
    const uint32_t scaled = level > NT01_BL_LPM_EXP_STEP ? (level - NT01_BL_LPM_EXP_STEP) : NT01_BL_MACOS_MIN_LEVEL;
    return scaled < NT01_BL_MACOS_MIN_LEVEL ? NT01_BL_MACOS_MIN_LEVEL : scaled;
}

// Convenience weak-safe readers for kernel drivers (only linked if called).
static inline uint32_t nt01_power_read_mode(void)
{
    return NT01_PM_PRESENT(nt01_power_mode) ? __atomic_load_n(&nt01_power_mode, __ATOMIC_ACQUIRE) : NT01_PM_AUTO;
}

static inline uint32_t nt01_power_read_settings(void)
{
    return NT01_PM_PRESENT(nt01_pm_settings_mask) ? __atomic_load_n(&nt01_pm_settings_mask, __ATOMIC_ACQUIRE) : NT01_PM_SETTINGS_DEFAULT;
}

static inline bool nt01_power_bit_enabled(uint32_t bit)
{
    return (nt01_power_read_settings() & bit) != 0u;
}

static inline uint32_t nt01_power_read_charge_limit(void)
{
    return NT01_PM_PRESENT(nt01_charge_limit_pct) ? __atomic_load_n(&nt01_charge_limit_pct, __ATOMIC_ACQUIRE) : NT01_CHARGE_LIMIT_OFF;
}

static inline uint32_t nt01_power_read_kb_backlight(void)
{
    return NT01_PM_PRESENT(nt01_kb_backlight_level) ? __atomic_load_n(&nt01_kb_backlight_level, __ATOMIC_ACQUIRE) : 0u;
}

static inline uint32_t nt01_power_read_led_mode(void)
{
    return NT01_PM_PRESENT(nt01_led_mode) ? __atomic_load_n(&nt01_led_mode, __ATOMIC_ACQUIRE) : NT01_LED_MODE_AUTO;
}

#undef NT01_PM_WEAK
#undef NT01_PM_PRESENT

#ifdef __cplusplus
}
#endif

#endif
