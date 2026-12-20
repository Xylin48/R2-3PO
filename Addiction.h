#ifndef R2_ADDICTION_H
#define R2_ADDICTION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Persistent, behavior-derived preference/habit evaluator.
 * Enjoyment is 0..100. A high score alone never establishes addiction:
 * labels also require repeated voluntary choices spread across multiple days.
 */
int r2_addiction_init(void);
void r2_addiction_shutdown(void);
int r2_addiction_record_choice(const char *target, const char *target_type,
                               int enjoyment_0_100, const char *source,
                               const char *details);
/* Replay an already recorded voluntary choice at its original epoch seconds.
 * Zero retains the legacy unknown occurrence time; it never becomes a new
 * current-day choice. Existing delivered choices retain their identity.
 */
int r2_addiction_record_choice_at(const char *target, const char *target_type,
                                  int enjoyment_0_100, const char *source,
                                  const char *details, int64_t occurred_at);
/* Use the current score from Reality, or -1 if no rating was available. */
int r2_addiction_record_food_choice(const char *food, int learned_enjoyment,
                                    const char *details);
/* Ordered Reality food learning: stable key and original occurrence.
 * Exact duplicate returns 0; conflicting identity/error returns -1. */
int r2_addiction_deliver_food_once(const char *food, const char *key,
                                   int learned_enjoyment, int is_rating,
                                   const char *details, int64_t occurred_at);
int r2_addiction_rate_enjoyment(const char *target, const char *target_type,
                                int enjoyment_0_100, const char *source,
                                const char *details);
/* Caller frees the returned report. */
char *r2_addiction_report(void);

#ifdef __cplusplus
}
#endif
#endif
