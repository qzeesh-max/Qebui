/*
 * Qebui - End-to-End Intel DML Verification Suite
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Runs against REAL Intel Data Mover Library (libdml) using strict
 * DML_PATH_HW (fails immediately if emulated Intel DSA is not detected
 * or ENQCMD/SVA fails!) and DML_PATH_AUTO.
 */
#include <dml/dml.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK_OK(expr, msg)                                                 \
    do {                                                                    \
        dml_status_t _s = (expr);                                           \
        if (_s != DML_STATUS_OK) {                                          \
            fprintf(stderr, "FAIL: %s (status=%d)\n", (msg), (int)_s);      \
            return 1;                                                       \
        }                                                                   \
    } while (0)

static int run_path_suite(dml_path_t path, const char *path_name)
{
    printf("=== Running Intel DML suite on %s ===\n", path_name);

    uint32_t job_size = 0;
    CHECK_OK(dml_get_job_size(path, &job_size), "dml_get_job_size");
    dml_job_t *job = (dml_job_t *)calloc(1, job_size);
    if (!job) {
        fprintf(stderr, "FAIL: calloc job\n");
        return 1;
    }
    CHECK_OK(dml_init_job(path, job), "dml_init_job");

    const uint32_t len = 65536; /* Multi-page (>16 x 4KB pages) to stress SVA/PASID */
    uint8_t *src  = (uint8_t *)aligned_alloc(64, len);
    uint8_t *dst  = (uint8_t *)aligned_alloc(4096, len);
    uint8_t *dst2 = (uint8_t *)aligned_alloc(4096, len + 4096);
    uint8_t *delta = (uint8_t *)aligned_alloc(64, 4096);
    if (!src || !dst || !dst2 || !delta) {
        fprintf(stderr, "FAIL: aligned_alloc\n");
        return 1;
    }
    for (uint32_t i = 0; i < len; i++) {
        src[i] = (uint8_t)((i * 31u + 7u) & 0xFFu);
    }

    /* 1. DML_OP_NOP */
    job->operation = DML_OP_NOP;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "NOP");
    printf("  [PASS] DML_OP_NOP\n");

    /* 2. DML_OP_MEM_MOVE (64 KiB across many guest virtual pages) */
    memset(dst, 0, len);
    job->operation = DML_OP_MEM_MOVE;
    job->source_first_ptr = src;
    job->destination_first_ptr = dst;
    job->source_length = len;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "MEM_MOVE");
    if (memcmp(src, dst, len) != 0) {
        fprintf(stderr, "FAIL: MEM_MOVE data mismatch\n");
        return 1;
    }
    printf("  [PASS] DML_OP_MEM_MOVE (64 KiB)\n");

    /* 3. DML_OP_FILL */
    memset(dst, 0, len);
    job->operation = DML_OP_FILL;
    memset(job->pattern, 0x5A, sizeof(job->pattern));
    job->destination_first_ptr = dst;
    job->destination_length = 4096;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "FILL");
    for (uint32_t i = 0; i < 4096; i++) {
        if (dst[i] != 0x5A) {
            fprintf(stderr, "FAIL: FILL mismatch at %u\n", i);
            return 1;
        }
    }
    printf("  [PASS] DML_OP_FILL\n");

    /* 4. DML_OP_COMPARE (equal & mismatch) */
    memcpy(dst, src, 4096);
    job->operation = DML_OP_COMPARE;
    job->source_first_ptr = src;
    job->source_second_ptr = dst;
    job->source_length = 4096;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "COMPARE equal");
    if (job->result != 0) {
        fprintf(stderr, "FAIL: COMPARE equal expected 0, got %u\n", job->result);
        return 1;
    }
    dst[1234] ^= 0xFF;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "COMPARE mismatch");
    if (job->result != 1 || job->offset != 1234) {
        fprintf(stderr, "FAIL: COMPARE mismatch got res=%u off=%u\n", job->result, job->offset);
        return 1;
    }
    printf("  [PASS] DML_OP_COMPARE (equal + mismatch @ 1234)\n");

    /* 5. DML_OP_COMPARE_PATTERN */
    memset(dst, 0x5A, 4096);
    job->operation = DML_OP_COMPARE_PATTERN;
    memset(job->pattern, 0x5A, sizeof(job->pattern));
    job->source_first_ptr = dst;
    job->source_length = 4096;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "COMPARE_PATTERN");
    if (job->result != 0) {
        fprintf(stderr, "FAIL: COMPARE_PATTERN mismatch\n");
        return 1;
    }
    printf("  [PASS] DML_OP_COMPARE_PATTERN\n");

    /* 6. DML_OP_DUALCAST */
    memset(dst, 0, 4096);
    memset(dst2, 0, 4096);
    job->operation = DML_OP_DUALCAST;
    job->source_first_ptr = src;
    job->destination_first_ptr = dst;
    job->destination_second_ptr = dst2;
    job->source_length = 4096;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "DUALCAST");
    if (memcmp(src, dst, 4096) != 0 || memcmp(src, dst2, 4096) != 0) {
        fprintf(stderr, "FAIL: DUALCAST data mismatch\n");
        return 1;
    }
    printf("  [PASS] DML_OP_DUALCAST\n");

    /* 7. DML_OP_CRC ("123456789" -> 0xE3069283) */
    memcpy(src, "123456789", 9);
    job->operation = DML_OP_CRC;
    job->source_first_ptr = src;
    job->source_length = 9;
    job->crc_checksum_ptr = (uint32_t *)dst;
    *(uint32_t *)dst = 0;
    job->flags = 0;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "CRC");
    if (*(uint32_t *)dst != 0xE3069283u) {
        fprintf(stderr, "FAIL: CRC got 0x%08x, expected 0xE3069283\n", *(uint32_t *)dst);
        return 1;
    }
    printf("  [PASS] DML_OP_CRC (0xE3069283)\n");

    /* 8. DML_OP_COPY_CRC */
    memset(dst2, 0, 16);
    job->operation = DML_OP_COPY_CRC;
    job->source_first_ptr = src;
    job->destination_first_ptr = dst2;
    job->source_length = 9;
    *(uint32_t *)dst = 0;
    job->crc_checksum_ptr = (uint32_t *)dst;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "COPY_CRC");
    if (memcmp(dst2, "123456789", 9) != 0 || *(uint32_t *)dst != 0xE3069283u) {
        fprintf(stderr, "FAIL: COPY_CRC mismatch (crc=0x%08x)\n", *(uint32_t *)dst);
        return 1;
    }
    printf("  [PASS] DML_OP_COPY_CRC\n");

    /* 9. DML_OP_DELTA_CREATE & DML_OP_DELTA_APPLY */
    for (uint32_t i = 0; i < 256; i++) src[i] = (uint8_t)i;
    memcpy(dst, src, 256);
    dst[8] = 0xAA;
    dst[64] = 0xBB;
    job->operation = DML_OP_DELTA_CREATE;
    job->source_first_ptr = src;
    job->source_second_ptr = dst;
    job->source_length = 256;
    job->destination_first_ptr = delta;
    job->destination_length = 260;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "DELTA_CREATE");
    if (job->result != 1 || job->destination_length != 20) {
        fprintf(stderr, "FAIL: DELTA_CREATE res=%u len=%u\n", job->result, job->destination_length);
        return 1;
    }
    memcpy(dst2, src, 256);
    job->operation = DML_OP_DELTA_APPLY;
    job->source_first_ptr = delta;
    job->source_length = 20;
    job->destination_first_ptr = dst2;
    job->destination_length = 256;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "DELTA_APPLY");
    if (memcmp(dst, dst2, 256) != 0) {
        fprintf(stderr, "FAIL: DELTA_APPLY mismatch\n");
        return 1;
    }
    printf("  [PASS] DML_OP_DELTA_CREATE + DML_OP_DELTA_APPLY\n");

    /* 10. DML_OP_CACHE_FLUSH */
    job->operation = DML_OP_CACHE_FLUSH;
    job->destination_first_ptr = dst;
    job->destination_length = 4096;
    CHECK_OK(dml_execute_job(job, DML_WAIT_MODE_BUSY_POLL), "CACHE_FLUSH");
    printf("  [PASS] DML_OP_CACHE_FLUSH\n");

    CHECK_OK(dml_finalize_job(job), "dml_finalize_job");
    free(job);
    free(src);
    free(dst);
    free(dst2);
    free(delta);
    printf("=== ALL %s TESTS PASSED ===\n", path_name);
    return 0;
}

int main(void)
{
    if (run_path_suite(DML_PATH_HW, "DML_PATH_HW (Strict Hardware / Qebui DSA)") != 0) {
        return 1;
    }
    if (run_path_suite(DML_PATH_AUTO, "DML_PATH_AUTO") != 0) {
        return 1;
    }
    printf("\nSUCCESS: Intel DML detected and executed on Qebui emulated Intel DSA!\n");
    return 0;
}
