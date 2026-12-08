#ifndef OT_LAYOUT_GPOS_SINGLEPOSFORMAT3_HH
#define OT_LAYOUT_GPOS_SINGLEPOSFORMAT3_HH

#include "SinglePosFormat2.hh"

namespace OT {
namespace Layout {
namespace GPOS_impl {

/* DigitalKhatt color records use the four placement/advance slots for RGBA. */
struct SinglePosFormat3 : SinglePosFormat2_4<SmallTypes>
{
  bool apply (hb_ot_apply_context_t *c) const
  {
    TRACE_APPLY (this);
    hb_buffer_t *buffer = c->buffer;
    unsigned int index =
	(this + coverage).get_coverage (buffer->cur ().codepoint);
    if (likely (index == NOT_COVERED)) return_trace (false);

    const unsigned stride = valueFormat.get_len ();
    if (unlikely (index >= valueCount || stride < 3)) return_trace (false);
    const Value *rgba = &values[index * stride];
    hb_codepoint_t color = 0;
    for (unsigned channel = 0; channel < 3; channel++)
      color = (color << 8) | (unsigned (rgba[channel]) & 0xff);
    color <<= 8;

    /* Early DigitalKhatt writers emitted three-word RGB rows. Their reader
     * took alpha from the next word (the next row, or the adjacent coverage
     * header). Preserve those colors only when that word belongs to the table. */
    if (stride >= 4 || index + 1 < valueCount ||
        static_cast<const void *> (rgba + 3) == static_cast<const void *> (&(this+coverage)))
      color |= unsigned (rgba[3]) & 0xff;
    c->font->record_glyph_positioning (buffer->cur (), c->lookup_index, c->subtable_index, color);

    buffer->idx++;
    return_trace (true);
  }

  bool subset (hb_subset_context_t *c) const
  {
    const auto &glyphs = *c->plan->glyphset_gsub ();
    const auto &map = *c->plan->glyph_map;
    unsigned stride = valueFormat.get_len ();
    auto rows = values.as_array ((unsigned) valueCount * stride);
    auto it = + hb_zip (this+coverage, hb_range ((unsigned) valueCount))
              | hb_filter (glyphs, hb_first)
              | hb_map_retains_sorting (single_pos_value_mapper_t {map, rows, stride});
    if (!it) return false;
    auto *out = c->serializer->start_embed<SinglePosFormat3> ();
    if (!c->serializer->extend_min (out)) return false;
    out->format = format;
    out->serialize (c->serializer, this, valueFormat, it, valueFormat, &c->plan->layout_variation_idx_delta_map);
    return !c->serializer->in_error ();
  }
};

}
}
}
#endif
