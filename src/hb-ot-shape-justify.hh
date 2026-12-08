/* Private interface between shaping and the DigitalKhatt justifier. */
#ifndef HB_OT_SHAPE_JUSTIFY_HH
#define HB_OT_SHAPE_JUSTIFY_HH

#include "hb.hh"

struct hb_ot_shape_context_t;
struct hb_justify_range_t
{
  float minimum, maximum;

  int64_t choose (int64_t natural) const
  {
    if (minimum <= (double) natural && (double) natural <= maximum)
      return natural;
    // The nearest edge inside the requested interval, in integral font positions.
    double edge = (double) natural < minimum ? ceil ((double) minimum) : floor ((double) maximum);
    if (edge > maximum || edge < minimum)
      edge = round (((double) minimum + maximum) * 0.5);
    // Even an extreme target must leave room for differences of line advances.
    constexpr int64_t limit = INT64_MAX / 4;
    return (int64_t) hb_clamp (edge, -(double) limit, (double) limit);
  }
};

// Returns false when the selected shaper or font has no JTST strategy.
HB_INTERNAL bool
_hb_ot_try_shape_justify (hb_font_t *font, hb_buffer_t *buffer, const hb_feature_t *features,
                          unsigned num_features, const char * const *shapers,
                          const hb_justify_range_t &target, hb_bool_t *result);

HB_INTERNAL void
_hb_ot_justify_position (const hb_ot_shape_context_t &shape, const hb_justify_range_t &target);

HB_INTERNAL hb_bool_t
_hb_ot_shape_with_target (hb_shape_plan_t *plan, hb_font_t *font, hb_buffer_t *buffer,
                          const hb_feature_t *features, unsigned num_features,
                          const hb_justify_range_t *target);

#endif /* HB_OT_SHAPE_JUSTIFY_HH */
