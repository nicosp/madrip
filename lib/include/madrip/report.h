/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file report.h
 * A rip log's last line, a checksum of the rest: madrip_rip_log_checksum()
 * and madrip_rip_log_verify().
 */

#ifndef MADRIP_REPORT_H
#define MADRIP_REPORT_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>
#include <madrip/tags.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Rip log checksums                                                   */
/* ------------------------------------------------------------------ */

/** Room enough for the checksum line, its NUL included. */
#define MADRIP_RIP_LOG_CHECKSUM_SIZE 112

/**
 * The line that ends a signed log, without its line break:
 * "==== madrip log checksum (SHA-256) 64 hex digits ====", over every
 * byte of @p text.  It shows any change to the log, accidental or naive;
 * as madrip is open source there is no secret in it, so it cannot prove
 * that a log was not forged on purpose.  In @p line, of @p line_size
 * bytes (MADRIP_RIP_LOG_CHECKSUM_SIZE is enough);
 * MADRIP_ERR_INVALID_ARGUMENT if it does not fit.
 */
MADRIP_API madrip_status madrip_rip_log_checksum(const char *text, size_t size,
                                                 char *line, size_t line_size,
                                                 madrip_error *err);

/** What madrip_rip_log_verify() found. */
typedef enum madrip_rip_log_check {
    MADRIP_RIP_LOG_CHECK_OK,       /**< The checksum matches. */
    MADRIP_RIP_LOG_CHECK_CHANGED,  /**< It does not: the log was changed. */
    MADRIP_RIP_LOG_CHECK_UNSIGNED, /**< There is no checksum line. */
} madrip_rip_log_check;

/** Check a log's last line against the rest. */
MADRIP_API madrip_status madrip_rip_log_verify(const char *text, size_t size,
                                               madrip_rip_log_check *result,
                                               madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
