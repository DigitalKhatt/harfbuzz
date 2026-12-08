#ifndef HB_OT_LAYOUT_COMPLEX_HH
#define HB_OT_LAYOUT_COMPLEX_HH

#include "hb-ot-layout-gsub-table.hh"
#include <algorithm>

#ifndef HB_NO_OT_LAYOUT
namespace OT {
namespace Layout {
namespace GSUB_impl {

// Each enabled span is a separate input. Establish mask and syllable
// boundaries before applying IgnoreMarks or any other lookup flags.
struct ComplexChainInput
{
  explicit ComplexChainInput (hb_ot_apply_context_t *context)
    : c (context), end (context->buffer->idx)
  {
    auto *buffer = c->buffer;
    if (buffer->have_output && (buffer->out_len != buffer->idx || buffer->out_info != buffer->info))
      buffer->sync_so_far ();
    end = buffer->idx;
  }

  bool next_span ()
  {
    auto *buffer = c->buffer;
    while (end < buffer->len && !(buffer->info[end].mask & c->lookup_mask)) ++end;
    if (end >= buffer->len || !buffer->successful) return false;
    first = end++;
    while (end < buffer->len && (buffer->info[end].mask & c->lookup_mask) &&
           (!c->per_syllable || buffer->info[end].syllable () == buffer->info[first].syllable ()))
      ++end;
    read_positions ();
    return buffer->successful;
  }

  void read_positions ()
  {
    auto *buffer = c->buffer;
    glyphs.shrink (0, false);
    for (unsigned i = first; i < end; ++i)
      if (c->iter_context.may_skip (buffer->info[i]) == matcher_t::SKIP_NO) glyphs.push (i);
    c->iter_context.charge_skipped (end - first - glyphs.length);
    if (glyphs.in_error ()) buffer->successful = false;
  }

  unsigned index_at (unsigned raw) const
  { return glyphs.length ? std::lower_bound (glyphs.begin (), glyphs.end (), raw) - glyphs.begin () : 0; }

  hb_ot_apply_context_t *c;
  unsigned first = 0, end;
  hb_vector_t<unsigned> glyphs;
};

} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif /* !HB_NO_OT_LAYOUT */
#endif /* HB_OT_LAYOUT_COMPLEX_HH */
