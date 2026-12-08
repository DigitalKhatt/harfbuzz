/*
 * Copyright © 2009,2010  Red Hat, Inc.
 * Copyright © 2010,2011,2012  Google, Inc.
 *
 *  This is part of HarfBuzz, a text shaping library.
 *
 * Permission is hereby granted, without written agreement and without
 * license or royalty fees, to use, copy, modify, and distribute this
 * software and its documentation for any purpose, provided that the
 * above copyright notice and the following two paragraphs appear in
 * all copies of this software.
 *
 * IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE TO ANY PARTY FOR
 * DIRECT, INDIRECT, SPECIAL, INCIDENTAL, OR CONSEQUENTIAL DAMAGES
 * ARISING OUT OF THE USE OF THIS SOFTWARE AND ITS DOCUMENTATION, EVEN
 * IF THE COPYRIGHT HOLDER HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH
 * DAMAGE.
 *
 * THE COPYRIGHT HOLDER SPECIFICALLY DISCLAIMS ANY WARRANTIES, INCLUDING,
 * BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
 * FITNESS FOR A PARTICULAR PURPOSE.  THE SOFTWARE PROVIDED HEREUNDER IS
 * ON AN "AS IS" BASIS, AND THE COPYRIGHT HOLDER HAS NO OBLIGATION TO
 * PROVIDE MAINTENANCE, SUPPORT, UPDATES, ENHANCEMENTS, OR MODIFICATIONS.
 *
 * Red Hat Author(s): Behdad Esfahbod
 * Google Author(s): Behdad Esfahbod
 */

/* DigitalKhatt JTST line justification. */
#include "hb.hh"

#if !defined(HB_NO_JUSTIFICATION) && !defined(HB_NO_OT_SHAPE)
#include "hb-ot-shape-justify.hh"
#include "hb-ot-layout-jtst-context.hh"
#include "hb-ot-layout-gsub-table.hh"
#include "hb-ot-layout-jtst-table.hh"
#include "hb-shape-plan.hh"

static bool
apply_justification_gsub (hb_font_t *font, hb_buffer_t *buffer, const OT::JtstLookupList &lookups,
                          OT::JustificationContext *collector = nullptr)
{
  const auto &gsub = *font->face->table.GSUB;
  bool ran = false;
  for (unsigned index : lookups)
  {
    const auto *accel = gsub.get_accel (index);
    if (unlikely (!accel)) continue;
    OT::hb_ot_apply_context_t ac (0, font, buffer);
    ac.set_recurse_func (OT::SubstLookup::template dispatch_recurse_func<OT::hb_ot_apply_context_t>);
    ac.justifier = collector;
    ac.set_lookup_index (index);
    ac.set_lookup_mask (hb_mask_t (1) << (sizeof (hb_mask_t) * 8 - 1), false);
    ac.set_auto_zwj (true, false);
    ac.set_auto_zwnj (true, false);
    hb_ot_layout_substitute_lookup (&ac, gsub.table->get_lookup (index), *accel);
    ran = true;
  }
  return ran;
}

void
OT::JustificationContext::collect (const hb_ot_apply_context_t &c, const Layout::GSUB_impl::JustParams &p)
{
  candidates.emplace_back ();
  auto &e = candidates.back ();
  e.substitute = p.substitute;
  e.MinLeftTatweel = p.minLeftTatweel.to_float ();
  e.MaxLeftTatweel = p.maxLeftTatweel.to_float ();
  e.MinRightTatweel = p.minRightTatweel.to_float ();
  e.MaxRightTatweel = p.maxRightTatweel.to_float ();
  e.startEndLig = static_cast<StartEndLig> (p.flags & 7);
  e.stretchIsAbsolute = p.flags & 8;
  e.shrinkIsAbsolute = p.flags & 16;
  e.index = c.buffer->have_output ? c.buffer->out_len : c.buffer->idx;
  e.sourceGlyph = c.buffer->cur ().codepoint;
  e.sourceCluster = c.buffer->cur ().cluster;
}

static bool
same_positioning_input (const hb_glyph_info_t &a, const hb_glyph_info_t &b)
{
  return a.codepoint == b.codepoint && a.cluster == b.cluster &&
         !((a.mask ^ b.mask) & ~HB_GLYPH_FLAG_DEFINED) &&
         a.var1.u32 == b.var1.u32 && a.var2.u32 == b.var2.u32;
}

OT::JustificationContext::JustificationContext (const hb_ot_shape_context_t &shape)
    : shape (shape), font (shape.font), buffer (shape.buffer)
{
  const hb_tag_t tag = HB_TAG ('s', 'h', 'r', '1');
  const auto &gpos = *font->face->table.GPOS->table;
  const auto &feature = gpos.get_feature (shape.plan->map.get_feature_index (1, tag));
  positioningMasks.resize (gpos.get_lookup_count (), ~hb_mask_t (0));
  for (unsigned i = 0; i < feature.get_lookup_count (); i++)
    enablePositioning (feature.get_lookup_index (i), 0);
}

OT::JustificationContext::~JustificationContext () { hb_buffer_destroy (trial); }

int64_t
OT::JustificationContext::positionedWidth (const int64_t *beforeAfterGsub)
{
  if (!buffer->len) return 0;
  const auto &after = font->face->table.JTST->get_after_gsub ().get_lookups ();
  if (beforeAfterGsub && !after.len) return *beforeAfterGsub;
  if (!trial)
  {
    trial = hb_buffer_create_similar (buffer);
    track = shape.plan->apply_gpos && !buffer->messaging ();
    const auto &gpos = *font->face->table.GPOS->table;
    for (unsigned i = 0; track && i < gpos.get_lookup_count (); i++)
    {
      unsigned type = gpos.get_lookup (i).effective_type ();
      track = type >= 1 && type <= 8;
    }
  }
  if (unlikely (!trial->successful || !trial->ensure (buffer->len)))
  { buffer->successful = false; return 0; }

  if (track)
    for (const auto &entry : recentWidths)
      if (entry.scratchFlags == buffer->scratch_flags && entry.input.size () == buffer->len &&
          !hb_memcmp (entry.input.data (), buffer->info, buffer->len * sizeof (*buffer->info)))
        return entry.width;

  // Position the shaped line with the same plan, flags and glyph instances.
  // GPOS can change a neighbour's advance and writes attachment metadata.
  trial->len = buffer->len;
  trial->idx = 0;
  trial->props = buffer->props;
  trial->content_type = buffer->content_type;
  trial->scratch_flags = buffer->scratch_flags;
  trial->allocated_var_bits = buffer->allocated_var_bits;
  trial->max_ops = buffer->max_ops;
  trial->max_len = buffer->max_len;
  trial->flags = buffer->flags;
  hb_memcpy (trial->context, buffer->context, sizeof (trial->context));
  hb_memcpy (trial->context_len, buffer->context_len, sizeof (trial->context_len));
  trial->serial = buffer->serial;
  hb_memcpy (trial->info, buffer->info, buffer->len * sizeof (*buffer->info));
#ifndef HB_NO_BUFFER_MESSAGE
  trial->message_func = buffer->message_func;
  trial->message_data = buffer->message_data;
#endif
  apply_justification_gsub (font, trial, after);
  buffer->max_ops = trial->max_ops;
  if (unlikely (!trial->successful || trial->shaping_failed || trial->max_ops <= 0))
  {
    buffer->successful = false;
    buffer->shaping_failed |= trial->shaping_failed;
    return 0;
  }
  bool unchanged = beforeAfterGsub && trial->len == buffer->len;
  for (unsigned i = 0; unchanged && i < trial->len; i++)
    unchanged = same_positioning_input (trial->info[i], buffer->info[i]) &&
                trial->info[i].instance_id == buffer->info[i].instance_id;
  if (unchanged) return *beforeAfterGsub;
  if (track)
  {
    replay = topology.size () == trial->len && trial->len;
    for (unsigned i = 0; replay && i < trial->len; i++)
      replay = same_positioning_input (topology[i], trial->info[i]);
    if (!replay)
    {
      matches.clear ();
      topology.assign (trial->info, trial->info + trial->len);
    }
    cursor = 0;
  }
  auto measure = shape;
  measure.buffer = trial;
  measure.position_glyphs (this, track);
  buffer->max_ops = trial->max_ops;
  buffer->successful &= trial->successful && trial->max_ops > 0;
  buffer->shaping_failed |= trial->shaping_failed;
  int64_t width = getWidth (trial);
  if (track && buffer->successful && !buffer->shaping_failed)
  {
    auto &entry = recentWidths[nextWidth++ % ARRAY_LENGTH (recentWidths)];
    entry.input.assign (buffer->info, buffer->info + buffer->len);
    entry.width = width;
    entry.scratchFlags = buffer->scratch_flags;
  }
  return width;
}

void
OT::JustificationContext::position_line (const hb_justify_range_t &target)
{
  shape.position_glyphs (this);
  const hb_mask_t posMask = shape.plan->map.get_mask (HB_TAG ('s', 'h', 'r', '1'));
  buffer->add_masks (posMask);
  const int64_t natural = getWidth (buffer);
  targetWidth = target.choose (natural);
  int64_t diff = targetWidth - natural;
  const bool stretch = diff > 0;
  const auto &jtst = *font->face->table.JTST;
  const auto &steps = stretch ? jtst.get_stretch_steps () : jtst.get_shrink_steps ();
  bool needPosition = false;
  std::vector<hb_glyph_info_t> stepInput;
  for (unsigned i = 0; i < steps.len && buffer->successful && (stretch ? diff > 0 : diff < 0); i++)
  {
    const auto &step = steps[i];
    const auto &lookups = step.get_lookups ();
    if (!lookups.len) continue;
    clear ();
    if (step.isSubtitution ())
    {
      if (!needPosition)
      {
        const int64_t current = targetWidth - diff;
        diff = targetWidth - positionedWidth (&current);
      }
      stepInput.assign (buffer->info, buffer->info + buffer->len);
      const auto oldFlags = buffer->scratch_flags;
      const auto oldSerial = buffer->serial;
      if (!apply_justification_gsub (font, buffer, lookups, this)) continue;
      bool edited = stepInput.size () != buffer->len;
      for (unsigned j = 0; !edited && j < buffer->len; j++)
        edited = stepInput[j].instance_id != buffer->info[j].instance_id ||
                 !same_positioning_input (stepInput[j], buffer->info[j]);
      if (edited)
      {
        // A normal GSUB lookup acts immediately. Test the step before
        // allocating any deferred format 10 candidates on its output.
        const int64_t remaining = targetWidth - positionedWidth ();
        if (stretch ? remaining < 0 : remaining > 0)
        {
          buffer->len = stepInput.size ();
          buffer->scratch_flags = oldFlags;
          buffer->serial = oldSerial;
          hb_memcpy (buffer->info, stepInput.data (), stepInput.size () * sizeof (*buffer->info));
          clear ();
        }
        else
        {
          diff = remaining;
          remapCandidates ();
        }
      }
      if (stretch ? diff > 0 : diff < 0) justify (diff, i + 1 == steps.len);
      needPosition = true;
      if (withinRounding) break;
    }
    else
    {
      for (unsigned index : lookups) enablePositioning (index, posMask);
      invalidateMatches ();
      shape.position_glyphs (this);
      diff = targetWidth - getWidth (buffer);
      needPosition = false;
    }
  }
  if (needPosition && buffer->successful)
  {
    apply_justification_gsub (font, buffer, jtst.get_after_gsub ().get_lookups (), this);
    shape.position_glyphs (this);
  }
}

static bool
shape_justified_line (hb_shape_plan_t *plan, hb_font_t *font, hb_buffer_t *buffer,
                      const hb_feature_t *features, unsigned count, const hb_justify_range_t &target)
{
  buffer->enter ();
  bool ok = font->data.ot && _hb_ot_shape_with_target (plan, font, buffer, features, count, &target);
  if (ok && buffer->content_type == HB_BUFFER_CONTENT_TYPE_UNICODE)
    buffer->content_type = HB_BUFFER_CONTENT_TYPE_GLYPHS;
  if (buffer->max_ops <= 0) buffer->shaping_failed = true;
  buffer->leave ();
  return ok && buffer->successful && !buffer->shaping_failed;
}

bool
_hb_ot_try_shape_justify (hb_font_t *font, hb_buffer_t *buffer, const hb_feature_t *features,
                          unsigned num_features, const char * const *shapers,
                          const hb_justify_range_t &target, hb_bool_t *result)
{
  if (!buffer->len) { *result = true; return true; }
  if (!HB_DIRECTION_IS_HORIZONTAL (buffer->props.direction)) return false;
  const auto &jtst = *font->face->table.JTST;
  if (!jtst.get_stretch_steps ().len && !jtst.get_shrink_steps ().len) return false;

  auto *plan = hb_shape_plan_create_cached2 (font->face, &buffer->props, features, num_features,
                                             font->coords, font->num_coords, shapers);
  if (plan->key.shaper_func != _hb_ot_shape)
  {
    hb_shape_plan_destroy (plan);
    return false;
  }

#ifndef HB_NO_BUFFER_VERIFY
  hb_buffer_t *reference = nullptr;
  if (buffer->flags & HB_BUFFER_FLAG_VERIFY)
  {
    // Fragment verification cannot reproduce a line-wide width budget.
    reference = hb_buffer_create_similar (buffer);
    reference->flags = (hb_buffer_flags_t) (reference->flags & ~HB_BUFFER_FLAG_VERIFY);
    hb_buffer_append (reference, buffer, 0, -1);
  }
#endif
  *result = target.minimum <= target.maximum &&
            shape_justified_line (plan, font, buffer, features, num_features, target);
#ifndef HB_NO_BUFFER_VERIFY
  if (reference)
  {
    *result = *result && reference->successful &&
              shape_justified_line (plan, font, reference, features, num_features, target) &&
              hb_buffer_diff (buffer, reference, (hb_codepoint_t) -1, 0) == HB_BUFFER_DIFF_FLAG_EQUAL;
    for (unsigned i = 0; *result && i < buffer->len; i++)
      *result = buffer->info[i].instance_id == reference->info[i].instance_id &&
                buffer->pos[i].instance_id == reference->pos[i].instance_id;
    hb_buffer_destroy (reference);
  }
#endif
  hb_shape_plan_destroy (plan);
  return true;
}

void
_hb_ot_justify_position (const hb_ot_shape_context_t &shape, const hb_justify_range_t &target)
{
  OT::JustificationContext justifier (shape);
  justifier.position_line (target);
}

bool
OT::JustificationContext::apply_lookup (hb_ot_apply_context_t *c, const PosLookup &lookup,
                                        const hb_ot_layout_lookup_accelerator_t &accel,
                                        unsigned ordinal)
{
  if (!trackingMatches (c->buffer)) return false;
  hb_buffer_t *buffer = c->buffer;
  c->set_lookup_props (lookup.get_props ());
  const unsigned subtable_count = lookup.get_subtable_count ();
  const bool cached = accel.cache_enter (c);
  buffer->idx = 0;
  if (replay)
  {
    while (cursor < matches.size () && matches[cursor].lookup == ordinal)
    {
      buffer->idx = matches[cursor++].index;
      accel.apply (c, subtable_count, cached);
    }
  }
  else
  {
    while (buffer->idx < buffer->len && buffer->successful)
    {
      unsigned index = buffer->idx;
      if (accel.may_have (buffer->cur ().codepoint) &&
          (buffer->cur ().mask & c->lookup_mask) &&
          c->check_glyph_property (&buffer->cur (), c->lookup_props) &&
          accel.apply (c, subtable_count, cached))
        matches.push_back ({ordinal, index});
      else
        (void) buffer->next_glyph ();
    }
  }
  buffer->idx = buffer->len;
  if (cached) accel.cache_leave (c);
  return true;
}

#endif
