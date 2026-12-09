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

// Both TDFA encodings commit the same opaque GSUB calls after lookahead.
struct ComplexChainMatch
{
  ComplexChainMatch (ComplexChainInput& input_, const Array16Of<HBUINT16>& lookups_,
                     unsigned start_, unsigned begin_, unsigned raw)
    : input (input_), lookups (lookups_), start (start_), begin (begin_), inspected (raw) {}

  ComplexChainInput& input;
  const Array16Of<HBUINT16>& lookups;
  unsigned start, begin, inspected;
  unsigned caret = UINT_MAX, last = 0;
  bool called = false, changed = false;

  bool charge (unsigned n) const
  {
    auto *buffer = input.c->buffer;
    if (unlikely (buffer->max_ops <= 0 || n >= unsigned (buffer->max_ops))) {
      buffer->successful = false;
      return false;
    }
    buffer->max_ops -= n;
    return true;
  }

  void protect () const
  {
    unsigned first = begin;
    if (first && first == start && inspected > input.glyphs[start]) --first;
    input.c->buffer->unsafe_to_break (input.glyphs[first], inspected + 1);
  }

  bool apply (unsigned tag, unsigned raw)
  {
    if (tag == 0xffff) { caret = raw; return true; }
    called = true;
    last = hb_max (last, raw);
    const unsigned lookup = lookups[tag];
    // An omitted subset lookup still contributes its target to the resume.
    if (lookup == 0xffff) return true;
    auto *c = input.c;
    auto *buffer = c->buffer;
    const auto& gsub = *c->face->table.GSUB->table;
    if (lookup >= gsub.get_lookup_count ()) return false;
    auto type = gsub.get_lookup (lookup).effective_type ();
    if (type != SubstLookupSubTable::Single && type != SubstLookupSubTable::Alternate) return false;
    if (!charge (1) || !buffer->move_to (raw)) return false;
    auto before = c->iter_context.may_skip (buffer->cur ());
    c->recurse (lookup);
    if (!buffer->successful) return false;
    changed |= before != c->iter_context.may_skip (buffer->info[raw]);
    return true;
  }

  unsigned resume ()
  {
    unsigned raw = 1 + (caret != UINT_MAX ? caret : called ? last : input.glyphs[start]);
    if (changed) input.read_positions ();
    return input.index_at (raw);
  }
};

template <typename Machine, typename Attempt>
static bool run_complex_chain (const Machine& machine, hb_ot_apply_context_t *c, Attempt attempt)
{
  ComplexChainInput input (c);
  const auto& classes = machine.get_coverage ();
  bool matched = false;
  while (input.next_span ())
    for (unsigned start = 0; start < input.glyphs.length && c->buffer->successful;) {
      unsigned raw = input.glyphs[start];
      if (!classes.get_class (c->buffer->info[raw].codepoint)) { ++start; continue; }
      unsigned back = hb_min (start, unsigned (machine.maxBackup));
      ComplexChainMatch match {input, &machine + machine.lookups, start, start - back, raw};
      if (attempt (match, machine.backupNode[back])) {
        matched = true;
        start = match.resume ();
      } else ++start;
    }
  if (matched && c->buffer->successful) (void) c->buffer->move_to (c->buffer->len);
  // An earlier winner may already have committed callbacks when work runs out.
  if (unlikely (c->buffer->in_error ()))
    c->buffer->scratch_flags |= HB_BUFFER_SCRATCH_FLAG_COMPLEX_CHAIN_FAILED;
  return matched;
}

} // namespace GSUB_impl
} // namespace Layout
} // namespace OT
#endif /* !HB_NO_OT_LAYOUT */
#endif /* HB_OT_LAYOUT_COMPLEX_HH */
