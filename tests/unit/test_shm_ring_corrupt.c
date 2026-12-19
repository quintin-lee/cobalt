/**
 * @file test_shm_ring_corrupt.c
 * @brief Companion suite for shm_ring: SPSC/MPMC init/attach against
 *        invalid and corrupted shared-memory headers.
 */

#include "cobalt/container/shm_ring.h"
#include "cobalt/runtime/error.h"
#include "test_framework.h"

#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

void test_shm_ring_corrupted_headers(void)
{
    printf("Testing SPSC/MPMC init and attach against invalid or corrupted headers...\n");

    _Alignas(64) uint8_t buffer[4096];

    /* SPSC: capacity below one aligned frame is rejected at init time */
    cobalt_shm_spsc_t *spsc = NULL;
    TEST_ASSERT(cobalt_shm_spsc_init(buffer, sizeof(buffer), 4, &spsc) ==
                COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_shm_spsc_init(buffer, sizeof(buffer), 2048, &spsc) == COBALT_SUCCESS);
    TEST_ASSERT(spsc != NULL);

    /* Corrupt the magic: attach must reject */
    cobalt_shm_header_t *hdr = cobalt_shm_spsc_get_header(spsc);
    TEST_ASSERT(hdr != NULL);
    hdr->magic ^= 1;
    cobalt_shm_spsc_detach(spsc);
    cobalt_shm_spsc_t *att = NULL;
    TEST_ASSERT(cobalt_shm_spsc_attach(buffer, sizeof(buffer), &att) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    /* Corrupt the capacity below the single-frame minimum: attach must reject */
    hdr->magic    = COBALT_SHM_MAGIC;
    hdr->capacity = 4;
    TEST_ASSERT(cobalt_shm_spsc_attach(buffer, sizeof(buffer), &att) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    /* Restore the header: attach succeeds again */
    hdr->capacity = 2048;
    TEST_ASSERT(cobalt_shm_spsc_attach(buffer, sizeof(buffer), &att) == COBALT_SUCCESS);
    cobalt_shm_spsc_detach(att);

    /* MPMC: corrupted slot_size and capacity are rejected at attach time */
    cobalt_shm_mpmc_t *mpmc = NULL;
    TEST_ASSERT(cobalt_shm_mpmc_init(buffer, sizeof(buffer), 8, 64, &mpmc) == COBALT_SUCCESS);
    TEST_ASSERT(mpmc != NULL);
    cobalt_shm_header_t *mh = cobalt_shm_mpmc_get_header(mpmc);
    TEST_ASSERT(mh != NULL);
    mh->slot_size = 0xFFFFFFFFu;
    cobalt_shm_mpmc_detach(mpmc);
    cobalt_shm_mpmc_t *matt = NULL;
    TEST_ASSERT(cobalt_shm_mpmc_attach(buffer, sizeof(buffer), &matt) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    mh->slot_size = 64;
    mh->capacity  = 3; /* not a power of two / below minimum */
    TEST_ASSERT(cobalt_shm_mpmc_attach(buffer, sizeof(buffer), &matt) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    printf("  corrupted/invalid header attach tests passed\n");
}

