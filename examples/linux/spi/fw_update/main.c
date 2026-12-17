/**
 * @file main.c
 * @brief Example showing how to perform an update of the TROPIC01 firmware using Libtropic with Linux
 * SPI.
 * @copyright Copyright (c) 2020-2026 Tropic Square s.r.o.
 *
 * @license For the license see LICENSE.md in the root directory of this source tree.
 */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fw_CPU.h"
#include "fw_SPECT.h"
#include "libtropic.h"
#include "libtropic_common.h"
#include "libtropic_mbedtls_v4.h"
#include "libtropic_port_linux_spi.h"
#include "psa/crypto.h"

// Choose pairing keypair for slot 0 (used only if LT_DISABLE_MAINTENANCE_MODE CMake option is set).
#if LT_USE_SH0_ENG_SAMPLE
#define LT_EX_SH0_PRIV lt_sh0priv_eng_sample
#define LT_EX_SH0_PUB lt_sh0pub_eng_sample
#elif LT_USE_SH0_PROD0
#define LT_EX_SH0_PRIV lt_sh0priv_prod0
#define LT_EX_SH0_PUB lt_sh0pub_prod0
#endif

#if LT_DISABLE_MAINTENANCE_MODE
// Tracks whether the Maintenance Mode had to be enabled before starting the FW update.
bool g_maintenance_mode_was_enabled = false;

lt_ret_t check_and_enable_maintenance_mode(lt_handle_t *lt_handle)
{
    lt_ret_t ret;

    printf("\nChecking if Maintenance Mode is enabled and enabling it in R-Config if needed:\n");

    // Establish Secure Channel Session so we can read I-Config/R-Config.
    printf("  - Starting Secure Session with key slot %d...", (int)TR01_PAIRING_KEY_SLOT_INDEX_0);
    // Keys are chosen based on the CMake option LT_SH0_KEYS.
    ret = lt_verify_chip_and_start_secure_session(lt_handle, LT_EX_SH0_PRIV, LT_EX_SH0_PUB,
                                                  TR01_PAIRING_KEY_SLOT_INDEX_0);
    if (LT_OK != ret) {
        fprintf(stderr, "\nFailed to start Secure Session with key %d, ret=%s\n",
                (int)TR01_PAIRING_KEY_SLOT_INDEX_0, lt_ret_verbose(ret));
        fprintf(stderr,
                "Check if you use correct SH0 keys! Hint: if you use an engineering sample chip, "
                "compile with "
                "-DLT_SH0_KEYS=eng_sample\n");
        return ret;
    }
    printf("OK\n");

    // Read I-Config and check if Maintenance Mode is enabled.
    uint32_t i_config_cfg_startup;
    printf("  - Reading I-Config[CFG_START_UP]...");
    ret = lt_i_config_read(lt_handle, TR01_CFG_START_UP_ADDR, &i_config_cfg_startup);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to read I-Config[CFG_START_UP], ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    printf("OK\n");

    printf("  - Checking if Maintenance Mode is enabled in I-Config[CFG_START_UP]...");
    if (!(i_config_cfg_startup & BOOTLOADER_CO_CFG_START_UP_MAINTENANCE_ENA_MASK)) {
        fprintf(stderr,
                "\nMaintenance Mode is not enabled in I-Config -> FW Update cannot be performed.\n");
        return LT_FAIL;
    }
    printf("OK\n");

    // Read R-Config and check if Maintenance Mode is enabled.
    // The whole R-Config is read in case we need to modify it, as it has to be completely erased
    // before writing again.
    lt_config_t r_config;
    printf("  - Reading R-Config...");
    ret = lt_read_whole_R_config(lt_handle, &r_config);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to read R-Config, ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    printf("OK\n");

    printf("  - Read R-Config (acts as a backup):\n");
    for (int i = 0; i < LT_CONFIG_OBJ_CNT; i++) {
        printf("    - %s= 0x%08" PRIx32 "\n", cfg_desc_table[i].desc, r_config.obj[i]);
    }

    printf("  - Checking if Maintenance Mode is enabled in R-Config[CFG_START_UP]...");
    if (!(r_config.obj[TR01_CFG_START_UP_IDX] & BOOTLOADER_CO_CFG_START_UP_MAINTENANCE_ENA_MASK)) {
        printf("Disabled, will enable it\n");
        printf("    - Erasing R-Config...");
        ret = lt_r_config_erase(lt_handle);
        if (ret != LT_OK) {
            fprintf(stderr, "\nFailed to erase R-Config, ret=%s\n", lt_ret_verbose(ret));
            return ret;
        }
        printf("OK\n");

        r_config.obj[TR01_CFG_START_UP_IDX] |= BOOTLOADER_CO_CFG_START_UP_MAINTENANCE_ENA_MASK;
        printf("    - Writing modified R-Config...");
        ret = lt_write_whole_R_config(lt_handle, &r_config);
        if (ret != LT_OK) {
            fprintf(stderr, "\nFailed to write R-Config, ret=%s\n", lt_ret_verbose(ret));
            fprintf(stderr,
                    "WARNING: R-Config is left in an erased state - the state before erasing is "
                    "printed above.\n");
            return ret;
        }
        printf("OK\n");
        g_maintenance_mode_was_enabled = true;

        printf("    - Rebooting TROPIC01 to apply R-Config changes...");
        ret = lt_reboot(lt_handle, TR01_REBOOT);
        if (ret != LT_OK) {
            fprintf(stderr, "\nlt_reboot() failed, ret=%s\n", lt_ret_verbose(ret));
            fprintf(stderr,
                    "WARNING: R-Config (with Maintenance Mode enabled) was written but not applied "
                    "yet. It will be applied on next TROPIC01 reboot/power-cycle.\n");
            return ret;
        }
        printf("OK\n");
    }
    else {
        printf("OK\n");
    }

    return LT_OK;
}

lt_ret_t disable_maintenance_mode(lt_handle_t *lt_handle)
{
    lt_ret_t ret;

    printf("\nDisabling Maintenance Mode in R-Config (reduces the attack surface):\n");

    printf("  - Starting Secure Session with key slot %d...", (int)TR01_PAIRING_KEY_SLOT_INDEX_0);
    // Keys are chosen based on the CMake option LT_SH0_KEYS.
    ret = lt_verify_chip_and_start_secure_session(lt_handle, LT_EX_SH0_PRIV, LT_EX_SH0_PUB,
                                                  TR01_PAIRING_KEY_SLOT_INDEX_0);
    if (LT_OK != ret) {
        fprintf(stderr, "\nFailed to start Secure Session with key %d, ret=%s\n",
                (int)TR01_PAIRING_KEY_SLOT_INDEX_0, lt_ret_verbose(ret));
        return ret;
    }
    printf("OK\n");

    lt_config_t r_config;
    printf("  - Reading R-Config...");
    ret = lt_read_whole_R_config(lt_handle, &r_config);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to read R-Config, ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    printf("OK\n");

    printf("  - Erasing R-Config...");
    ret = lt_r_config_erase(lt_handle);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to erase R-Config, ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    printf("OK\n");

    printf("  - Disabling Maintenance Mode in R-Config...");
    r_config.obj[TR01_CFG_START_UP_IDX] &= ~BOOTLOADER_CO_CFG_START_UP_MAINTENANCE_ENA_MASK;
    ret = lt_write_whole_R_config(lt_handle, &r_config);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to write R-Config, ret=%s\n", lt_ret_verbose(ret));
        fprintf(stderr,
                "WARNING: R-Config is left in an erased state - the state before erasing is printed "
                "above.\n");
        return ret;
    }
    printf("OK\n");

    printf("  - Rebooting TROPIC01 to apply R-Config changes...");
    ret = lt_reboot(lt_handle, TR01_REBOOT);
    if (ret != LT_OK) {
        fprintf(stderr, "\nlt_reboot() failed, ret=%s\n", lt_ret_verbose(ret));
        fprintf(stderr,
                "WARNING: R-Config (with Maintenance Mode disabled) was written but not applied yet. "
                "It will be applied on next TROPIC01 reboot/power-cycle.\n");
        return ret;
    }
    printf("OK\n");

    printf("  - Verifying that Maintenance Mode is not accessible...");
    ret = lt_reboot(lt_handle, TR01_MAINTENANCE_REBOOT);
    if (ret == LT_L2_RESP_DISABLED) {
        printf("OK\n");
    }
    else if (ret != LT_OK) {
        fprintf(stderr, "\nlt_reboot() failed, ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    else {
        fprintf(stderr, "\nMaintenance reboot succeeded! ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }

    return LT_OK;
}
#endif

lt_ret_t get_fw_versions(lt_handle_t *lt_handle)
{
    uint8_t cpu_fw_ver[TR01_L2_GET_INFO_RISCV_FW_SIZE] = {0};
    uint8_t spect_fw_ver[TR01_L2_GET_INFO_SPECT_FW_SIZE] = {0};

    printf("Reading firmware versions from TROPIC01...");
    lt_ret_t ret = lt_get_info_riscv_fw_ver(lt_handle, cpu_fw_ver);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to get RISC-V FW version, ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    ret = lt_get_info_spect_fw_ver(lt_handle, spect_fw_ver);
    if (ret != LT_OK) {
        fprintf(stderr, "\nFailed to get SPECT FW version, ret=%s\n", lt_ret_verbose(ret));
        return ret;
    }
    printf("OK\n");

    printf("TROPIC01 firmware versions:\n");
    printf("  - RISC-V FW version: %d.%d.%d\n", cpu_fw_ver[3], cpu_fw_ver[2], cpu_fw_ver[1]);
    printf("  - SPECT FW version: %d.%d.%d\n", spect_fw_ver[3], spect_fw_ver[2], spect_fw_ver[1]);

    return LT_OK;
}

int main(void)
{
    // Cosmetics: Disable buffering to keep output in order. You do not need to do this in your app if
    // you don't care about stdout/stderr output being shuffled or you use stdout only (or different
    // output mechanism altogether).
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    printf("==========================================\n");
    printf("==== TROPIC01 Firmware Update Example ====\n");
    printf("==========================================\n");

    // Cryptographic function provider initialization.
    //
    // In production, this would typically be done only once,
    // usually at the start of the application or before
    // the first use of cryptographic functions but no later than
    // the first occurrence of any Libtropic function
    psa_status_t status = psa_crypto_init();
    if (status != PSA_SUCCESS) {
        fprintf(stderr, "PSA Crypto initialization failed, status=%d (psa_status_t)\n", status);
        return -1;
    }

    // Libtropic handle.
    //
    // It is declared here (on stack) for
    // simplicity. In production, you put it on heap if needed.
    lt_handle_t lt_handle = {0};

    // Device structure.
    //
    // Modify this according to your environment. Default values
    // are compatible with RPi and our RPi shield.
    lt_dev_linux_spi_t device = {0};

    // LT_GPIO_DEV_PATH is defined in CMakeLists.txt. Pass
    // -DLT_GPIO_DEV_PATH=<path> to cmake if you want to change it.
    int dev_path_len = snprintf(device.gpio_dev, sizeof(device.gpio_dev), "%s", LT_GPIO_DEV_PATH);
    if (dev_path_len < 0 || (size_t)dev_path_len >= sizeof(device.gpio_dev)) {
        fprintf(
            stderr,
            "Error: LT_GPIO_DEV_PATH is too long for device.gpio_dev buffer (limit is %zu bytes).\n",
            sizeof(device.gpio_dev));
        mbedtls_psa_crypto_free();
        return -1;
    }

    // LT_SPI_DEV_PATH is defined in CMakeLists.txt. Pass
    // -DLT_SPI_DEV_PATH=<path> to cmake if you want to change it.
    dev_path_len = snprintf(device.spi_dev, sizeof(device.spi_dev), "%s", LT_SPI_DEV_PATH);
    if (dev_path_len < 0 || (size_t)dev_path_len >= sizeof(device.spi_dev)) {
        fprintf(stderr,
                "Error: LT_SPI_DEV_PATH is too long for device.spi_dev buffer (limit is %zu bytes).\n",
                sizeof(device.spi_dev));
        mbedtls_psa_crypto_free();
        return -1;
    }

    device.spi_speed = 5000000;  // 5 MHz (change if needed).
#ifdef LT_USBARMORY
    device.gpio_cs_num = 26;
#else
    device.gpio_cs_num = 25;  // GPIO 25 as on RPi shield.
#if LT_USE_INT_PIN
    device.gpio_int_num = 5;  // GPIO 5 as on RPi shield.
#endif
#endif
    lt_handle.l2.device = &device;

    // Crypto abstraction layer (CAL) context.
    lt_ctx_mbedtls_v4_t crypto_ctx;
    lt_handle.l3.crypto_ctx = &crypto_ctx;

    printf("Initializing handle...");
    lt_ret_t ret = lt_init(&lt_handle);
    if (LT_OK != ret) {
        fprintf(stderr, "\nFailed to initialize handle, ret=%s\n", lt_ret_verbose(ret));
        mbedtls_psa_crypto_free();
        return -1;
    }
    printf("OK\n");

    // First, we check versions of both updateable firmwares. To do that, we need TROPIC01 to **not**
    // be in the Start-up Mode. If there are valid firmwares, TROPIC01 will begin to execute them
    // automatically on boot.
    printf("Rebooting TROPIC01...");
    ret = lt_reboot(&lt_handle, TR01_REBOOT);
    if (ret != LT_OK) {
        fprintf(stderr, "\nlt_reboot() failed, ret=%s\n", lt_ret_verbose(ret));
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return -1;
    }
    printf("OK\n");

    if (get_fw_versions(&lt_handle) != LT_OK) {
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return -1;
    }

    printf("Versions to update to:\n");
    printf("  - RISC-V FW version: %d.%d.%d\n", fw_CPU_ver[3], fw_CPU_ver[2], fw_CPU_ver[1]);
    printf("  - SPECT FW version: %d.%d.%d\n", fw_SPECT_ver[3], fw_SPECT_ver[2], fw_SPECT_ver[1]);

    printf("Proceed with update? [y/N]: ");
    char user_input = getchar();
    if (user_input != 'y' && user_input != 'Y') {
        printf("\nUpdate cancelled by user.\n");
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return 0;
    }

#if LT_DISABLE_MAINTENANCE_MODE
    // We need to make sure we can reboot into Maintenance Mode to perform the FW update.
    if (LT_OK != check_and_enable_maintenance_mode(&lt_handle)) {
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return -1;
    }
#endif

    printf("\nUpdating TROPIC01 firmware...");
    // This helper function implements the recommended FW update process.
    ret = lt_do_mutable_fw_update(&lt_handle, fw_CPU, sizeof(fw_CPU), fw_SPECT, sizeof(fw_SPECT));
    if (ret != LT_OK) {
        fprintf(stderr, "\nlt_do_mutable_fw_update() failed, ret=%s\n", lt_ret_verbose(ret));
        fprintf(stderr,
                "Tip: turn logging on to see more information (compile with -DLT_LOG_LVL=Info)\n");
#if LT_DISABLE_MAINTENANCE_MODE
        if (g_maintenance_mode_was_enabled) {
            fprintf(stderr,
                    "WARNING: Due to the error, Maintenance Mode was kept enabled in R-Config!\n");
        }
#endif
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return -1;
    }
    printf("OK\n");

    if (get_fw_versions(&lt_handle) != LT_OK) {
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return -1;
    }

#if LT_DISABLE_MAINTENANCE_MODE
    // Warning: User shall disable Maintenance Mode only after both FW banks are updated with the
    // latest FW. If only one bank is updated (while the second one contains invalid FW), and
    // Maintenance Mode is disabled, the probability of bricking TROPIC01 increases. In this case, if
    // lt_do_mutable_fw_update() succeeds, it is safe to disable Maintenance Mode.
    if (LT_OK != disable_maintenance_mode(&lt_handle)) {
        lt_deinit(&lt_handle);
        mbedtls_psa_crypto_free();
        return -1;
    }
#else
    printf(
        "\nWARNING: We strongly recommend disabling Maintenance Mode in R-Config to reduce the attack "
        "surface.\n");
#endif

    printf("\nDeinitializing handle...");
    ret = lt_deinit(&lt_handle);
    if (LT_OK != ret) {
        fprintf(stderr, "\nFailed to deinitialize handle, ret=%s\n", lt_ret_verbose(ret));
        mbedtls_psa_crypto_free();
        return -1;
    }
    printf("OK\n");

    // Cryptographic function provider deinitialization.
    //
    // In production, this would be done only once, typically
    // during termination of the application.
    mbedtls_psa_crypto_free();

    return 0;
}
