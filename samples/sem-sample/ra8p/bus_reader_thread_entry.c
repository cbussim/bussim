/* RA8P (master) entry for the semaphore sample.
 *
 * Replaces the interrupt bus sample's reader entry in an independent
 * copy of that project. The bus sample's own sources stay linked
 * (the report thread uses its network-ready flag), but the reader
 * thread runs the semaphore exchange instead. This function never
 * returns.
 */

#define SEM_D 0
#include "sem_sample.h"

void bus_reader_thread_entry(void * pvParameters)
{
    (void) pvParameters;

    sem_run();
}
