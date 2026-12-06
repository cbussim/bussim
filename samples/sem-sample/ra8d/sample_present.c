/* RA8D (slave) entry for the semaphore sample.
 *
 * Replaces the interrupt bus sample's presenter in an independent
 * copy of that project. The network thread calls
 * sample_present_run() after bring-up; it never returns.
 *
 * The bus sample's interrupt callbacks stay as empty stubs: the
 * interrupt instances remain configured in this project copy, but
 * the semaphore sample is level-synchronized and does not use them.
 */

#include "sample_present.h"

#define SEM_D 1
#include "sem_sample.h"

void sample_present_run(void)
{
    sem_run();
}

void sample_clear_callback(external_irq_callback_args_t * p_args)
{
    (void) p_args;
}

void sample_wr_callback(external_irq_callback_args_t * p_args)
{
    (void) p_args;
}
