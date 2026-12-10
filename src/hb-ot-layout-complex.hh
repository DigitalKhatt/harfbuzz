#ifndef HB_OT_LAYOUT_COMPLEX_HH
#define HB_OT_LAYOUT_COMPLEX_HH

#include "hb-ot-layout-gsub-table.hh"
#include "hb-ot-layout-gpos-table.hh"
#include <algorithm>

#ifndef HB_NO_OT_LAYOUT
namespace OT {
namespace Layout {

// Each enabled span is a separate input. Establish mask and syllable
// boundaries before applying IgnoreMarks or any other lookup flags.
struct ComplexChainInput
{
  ComplexChainInput (hb_ot_apply_context_t *context, unsigned max_backup)
    : c (context), end (context->buffer->idx),
      anchored (context->table_index == 1 && context->nesting_level_left < HB_MAX_NESTING_LEVEL),
      anchor (end)
  {
    auto *buffer = c->buffer;
    if (buffer->have_output && (buffer->out_len != buffer->idx || buffer->out_info != buffer->info))
      buffer->sync_so_far ();
    end = buffer->idx;
    if (anchored && anchor < buffer->len)
      while (end && max_backup && same_span (end - 1, anchor)) {
        if (unlikely (--buffer->max_ops <= 0)) { buffer->successful = false; break; }
        if (c->iter_context.may_skip (buffer->info[--end]) == matcher_t::SKIP_NO) --max_backup;
      }
  }

  bool same_span (unsigned i, unsigned origin) const
  {
    const auto *info = c->buffer->info;
    return (info[i].mask & c->lookup_mask) &&
           (!c->per_syllable || info[i].syllable () == info[origin].syllable ());
  }

  bool next_span ()
  {
    auto *buffer = c->buffer;
    if (anchored) {
      if (end > anchor || anchor >= buffer->len || !same_span (anchor, anchor) || !buffer->successful) return false;
      first = end;
      end = anchor + 1;
      read_positions ();
      return buffer->successful && glyphs.length && glyphs[glyphs.length - 1] == anchor;
    }
    while (end < buffer->len && !(buffer->info[end].mask & c->lookup_mask)) ++end;
    if (end >= buffer->len || !buffer->successful) return false;
    first = end++;
    while (end < buffer->len && same_span (end, first))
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

  // A nested positioning lookup matches once at its caller's target.
  // Fetch lookahead only as far as the transitions actually read.
  bool has_position (unsigned j)
  {
    if (j < glyphs.length) return true;
    auto *buffer = c->buffer;
    if (anchored)
      while (end < buffer->len && same_span (end, anchor)) {
        if (unlikely (--buffer->max_ops <= 0)) { buffer->successful = false; break; }
        unsigned raw = end++;
        if (c->iter_context.may_skip (buffer->info[raw]) == matcher_t::SKIP_NO) {
          glyphs.push (raw);
          if (glyphs.in_error ()) { buffer->successful = false; return false; }
          return true;
        }
      }
    return false;
  }

  bool apply_lookup (unsigned lookup, unsigned raw, bool& changed)
  {
    auto *buffer = c->buffer;
    if (c->table_index == 1) {
      if (lookup >= c->face->table.GPOS->table->get_lookup_count () || !buffer->move_to (raw)) return false;
      c->recurse (lookup);
      return buffer->successful;
    }
    const auto& gsub = *c->face->table.GSUB->table;
    if (lookup >= gsub.get_lookup_count ()) return false;
    const unsigned type = gsub.get_lookup (lookup).effective_type ();
    // Saved GSUB positions require length-preserving substitutions.
    if ((type != SubstLookup::SubTable::Single && type != SubstLookup::SubTable::Alternate) ||
        !buffer->move_to (raw)) return false;
    auto before = c->iter_context.may_skip (buffer->cur ());
    c->recurse (lookup);
    if (!buffer->successful) return false;
    changed |= before != c->iter_context.may_skip (buffer->info[raw]);
    return true;
  }

  unsigned start_index () const { return anchored ? glyphs.length - 1 : 0; }
  hb_ot_apply_context_t *c;
  unsigned first = 0, end;
  const bool anchored;
  const unsigned anchor;
  hb_vector_t<unsigned> glyphs;
};

// Both TDFA encodings commit ordered lookup calls after lookahead.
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
    return charge (1) && input.apply_lookup (lookup, raw, changed);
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
  ComplexChainInput input (c, machine.maxBackup);
  const auto& classes = machine.get_coverage ();
  bool matched = false;
  while (input.next_span ())
    for (unsigned start = input.start_index (); start < input.glyphs.length && c->buffer->successful;) {
      unsigned raw = input.glyphs[start];
      if (!classes.get_class (c->buffer->info[raw].codepoint)) {
        if (input.anchored) break;
        ++start; continue;
      }
      unsigned back = hb_min (start, unsigned (machine.maxBackup));
      ComplexChainMatch match {input, &machine + machine.lookups, start, start - back, raw};
      bool won = attempt (match, machine.backupNode[back]);
      if (input.anchored) return won;
      if (won) {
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

} // namespace Layout
} // namespace OT
#endif /* !HB_NO_OT_LAYOUT */
#endif /* HB_OT_LAYOUT_COMPLEX_HH */
