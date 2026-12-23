/* Portable logging shim for the host simulator's PC/SC NFC backend.
 *
 * goldfish-nexus deviation: kern's nfc_pcsc.c includes <esp_log.h>; the
 * Nexus/goldfish host builds have no ESP-IDF, so this small header routes
 * the four macros it uses to stderr (only headers in components/nfc are
 * searched before system includes for these host builds). */
#pragma once
#include <stdio.h>
#define ESP_LOGE(tag, fmt, ...)                                                \
  fprintf(stderr, "[E][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...)                                                \
  fprintf(stderr, "[W][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...)                                                \
  fprintf(stderr, "[I][%s] " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...)                                                \
  fprintf(stderr, "[D][%s] " fmt "\n", tag, ##__VA_ARGS__)
