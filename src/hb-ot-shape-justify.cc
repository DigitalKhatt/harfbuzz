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
#include "hb-ot-shaper.hh"
#include "hb-set.hh"

// The shaping plan sets its top mask bit on every glyph.
static constexpr hb_mask_t jtst_lookup_mask = hb_mask_t (1) << (sizeof (hb_mask_t) * 8 - 1);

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
    OT::hb_ot_apply_context_t ac (0, font, buffer, gsub.get_blob ());
    ac.set_recurse_func (OT::SubstLookup::template dispatch_recurse_func<OT::hb_ot_apply_context_t>);
    ac.justifier = collector;
    ac.set_lookup_index (index);
    ac.set_lookup_mask (jtst_lookup_mask, false);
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
  if (!candidates.push_or_fail ()) { buffer->successful = false; return; }
  auto &e = candidates.tail ();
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
    : hadGpos (shape.plan->apply_gpos),
      plannedLookups (std::move (shape.plan->map.lookups[1])),
      plannedStages (std::move (shape.plan->map.stages[1])),
      shape (shape), font (shape.font), buffer (shape.buffer)
{}

OT::JustificationContext::~JustificationContext ()
{
  shape.plan->apply_gpos = hadGpos;
  shape.plan->map.lookups[1] = std::move (plannedLookups);
  shape.plan->map.stages[1] = std::move (plannedStages);
  hb_buffer_destroy (trial);
}

bool
OT::JustificationContext::preparePositioning (const JTST &jtst)
{
  if (!hadGpos) return true;
  // A lookup shared with an ordinary feature belongs to its JTST step on this line.
  hb_set_t reserved;
  for (const auto *steps : {&jtst.get_stretch_steps (), &jtst.get_shrink_steps ()})
    for (unsigned i = 0; i < steps->len; i++)
    {
      const auto &step = (*steps)[i];
      const bool gpos = !step.is_substitution ();
      const auto &indices = step.get_lookups ();
      buffer->max_ops -= 1 + (gpos ? (unsigned) indices.len : 0u);
      if (unlikely (buffer->max_ops <= 0)) { buffer->successful = false; return false; }
      if (gpos)
        for (unsigned index : indices) reserved.add (index);
    }

  auto &lookups = shape.plan->map.lookups[1];
  auto &stages = shape.plan->map.stages[1];
  unsigned i = 0;
  for (auto stage : plannedStages)
  {
    for (; i < stage.last_lookup; i++)
      if (!reserved.has (plannedLookups[i].index))
        lookups.push (plannedLookups[i]);
    stage.last_lookup = lookups.length;
    stages.push (stage);
  }
  buffer->successful &= !reserved.in_error () && !lookups.in_error () && !stages.in_error ();
  return buffer->successful;
}

bool
OT::JustificationContext::addPositioningStep (const JtstStep &step)
{
  const unsigned count = font->face->table.GPOS->table->get_lookup_count ();
  if (!count) return false;
  const auto &indices = step.get_lookups ();
  buffer->max_ops -= indices.len;
  if (unlikely (buffer->max_ops <= 0)) { buffer->successful = false; return false; }
  auto &lookups = shape.plan->map.lookups[1];
  auto &stages = shape.plan->map.stages[1];
  const unsigned first = lookups.length;
  // Append the encoded sequence, including repeated lookup indices.
  for (unsigned index : indices)
    if (index < count)
      lookups.push (hb_ot_map_t::lookup_map_t {(unsigned short) index, true, true, false, false,
                                               jtst_lookup_mask, JTST::tableTag});
  if (lookups.length != first)
    stages.push (hb_ot_map_t::stage_map_t {lookups.length, nullptr});
  buffer->successful &= !lookups.in_error () && !stages.in_error ();
  if (!buffer->successful || lookups.length == first) return false;

  if (!shape.plan->apply_gpos)
  {
    buffer->update_digest ();
    shape.plan->apply_gpos = true;
  }
  for (auto &entry : recentWidths) entry.input.clear ();
  return true;
}

bool
OT::JustificationContext::positionGlyphs (hb_buffer_t *line) const
{
  // Each new trial visits the accumulated schedule, even on a one-glyph line.
  line->max_ops -= shape.plan->map.lookups[1].length;
  if (unlikely (line->max_ops <= 0)) { line->successful = false; return false; }
  auto context = shape;
  context.buffer = line;
  line->clear_positions ();
  hb_ot_position_default (&context);
  hb_ot_position_plan (&context);
  return line->successful;
}

int64_t
OT::JustificationContext::positionedWidth (const int64_t *beforeAfterGsub)
{
  if (!buffer->len) return 0;
  const auto &after = font->face->table.JTST->get_after_gsub ().get_lookups ();
  if (beforeAfterGsub && !after.len) return *beforeAfterGsub;
  if (!trial)
  {
    trial = hb_buffer_create_similar (buffer);
    cacheWidths = shape.plan->apply_gpos && !buffer->messaging ();
    const auto &gpos = *font->face->table.GPOS->table;
    for (unsigned i = 0; cacheWidths && i < gpos.get_lookup_count (); i++)
    {
      unsigned type = gpos.get_lookup (i).effective_type ();
      cacheWidths = type >= 1 && type <= 8;
    }
  }
  if (unlikely (!trial->successful || !trial->ensure (buffer->len)))
  { buffer->successful = false; return 0; }

  if (cacheWidths)
    for (const auto &entry : recentWidths)
      if (entry.scratchFlags == buffer->scratch_flags && entry.input.length == buffer->len &&
          !hb_memcmp (entry.input.arrayZ, buffer->info, buffer->len * sizeof (*buffer->info)))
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
  trial->digest = buffer->digest;
  hb_memcpy (trial->info, buffer->info, buffer->len * sizeof (*buffer->info));
#ifndef HB_NO_BUFFER_MESSAGE
  trial->message_func = buffer->message_func;
  trial->message_data = buffer->message_data;
#endif
  apply_justification_gsub (font, trial, after);
  buffer->max_ops = trial->max_ops;
  if (unlikely (!trial->successful || trial->max_ops <= 0))
  {
    buffer->successful = false;
    return 0;
  }
  bool unchanged = beforeAfterGsub && trial->len == buffer->len;
  for (unsigned i = 0; unchanged && i < trial->len; i++)
    unchanged = same_positioning_input (trial->info[i], buffer->info[i]) &&
                trial->info[i].instance_id == buffer->info[i].instance_id;
  if (unchanged) return *beforeAfterGsub;
  positionGlyphs (trial);
  buffer->max_ops = trial->max_ops;
  buffer->successful &= trial->successful && trial->max_ops > 0;
  if (unlikely (!buffer->successful)) return 0;
  int64_t width = getWidth (trial);
  if (cacheWidths)
  {
    auto &entry = recentWidths[nextWidth++ % ARRAY_LENGTH (recentWidths)];
    entry.input.clear ();
    entry.input.extend (hb_array (buffer->info, buffer->len));
    if (entry.input.in_error ()) { buffer->successful = false; return width; }
    entry.width = width;
    entry.scratchFlags = buffer->scratch_flags;
  }
  return width;
}

void
OT::JustificationContext::justify_line (const hb_justify_range_t &target)
{
  const auto &jtst = *font->face->table.JTST;
  if (!preparePositioning (jtst) || !positionGlyphs (buffer)) return;
  const int64_t natural = getWidth (buffer);
  targetWidth = target.choose (natural);
  int64_t diff = targetWidth - natural;
  const bool stretch = diff > 0;
  const auto &steps = stretch ? jtst.get_stretch_steps () : jtst.get_shrink_steps ();
  bool needPosition = false;
  hb_vector_t<hb_glyph_info_t> stepInput;
  for (unsigned i = 0; i < steps.len && buffer->successful && (stretch ? diff > 0 : diff < 0); i++)
  {
    const auto &step = steps[i];
    const auto &lookups = step.get_lookups ();
    if (!lookups.len) continue;
    clear ();
    if (step.is_substitution ())
    {
      if (!needPosition)
      {
        const int64_t current = targetWidth - diff;
        diff = targetWidth - positionedWidth (&current);
      }
      stepInput.clear ();
      stepInput.extend (hb_array (buffer->info, buffer->len));
      if (stepInput.in_error ()) { buffer->successful = false; return; }
      const auto oldFlags = buffer->scratch_flags;
      const auto oldSerial = buffer->serial;
      if (!apply_justification_gsub (font, buffer, lookups, this)) continue;
      bool edited = stepInput.length != buffer->len;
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
          buffer->len = stepInput.length;
          buffer->scratch_flags = oldFlags;
          buffer->serial = oldSerial;
          hb_memcpy (buffer->info, stepInput.arrayZ, stepInput.length * sizeof (*buffer->info));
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
    else if (addPositioningStep (step))
    {
      if (!positionGlyphs (buffer)) return;
      diff = targetWidth - getWidth (buffer);
      needPosition = false;
    }
  }
  if (needPosition && buffer->successful)
  {
    apply_justification_gsub (font, buffer, jtst.get_after_gsub ().get_lookups (), this);
    positionGlyphs (buffer);
  }
}

static bool
shape_justified_line (hb_shape_plan_t *plan, hb_font_t *font, hb_buffer_t *buffer,
                      const hb_feature_t *features, unsigned count, const hb_justify_range_t &target)
{
  if (unlikely (!font->data.ot)) return false;
  buffer->enter ();
  hb_ot_shape_context_t shape {&plan->ot, font, font->face, buffer, features, count, buffer->props.direction};
  _hb_buffer_allocate_unicode_vars (buffer);
  hb_set_unicode_props (buffer, plan->ot.map.get_global_mask ());
  hb_insert_dotted_circle (buffer, font);
  hb_form_clusters (buffer);
  hb_ensure_native_direction (buffer);
  if (plan->ot.shaper->preprocess_text && buffer->message (font, "start preprocess-text"))
  {
    plan->ot.shaper->preprocess_text (&plan->ot, buffer, font);
    (void) buffer->message (font, "end preprocess-text");
  }

  hb_ot_substitute_pre (&shape);
  OT::JustificationContext (shape).justify_line (target);
  if (HB_DIRECTION_IS_BACKWARD (buffer->props.direction))
    hb_buffer_reverse (buffer);
  _hb_buffer_deallocate_gsubgpos_vars (buffer);
  hb_ot_substitute_post (&shape);
  hb_propagate_flags (buffer);
  _hb_buffer_deallocate_unicode_vars (buffer);
  buffer->props.direction = shape.target_direction;

  if (buffer->content_type == HB_BUFFER_CONTENT_TYPE_UNICODE)
    buffer->content_type = HB_BUFFER_CONTENT_TYPE_GLYPHS;
  if (buffer->max_ops <= 0) buffer->successful = false;
  buffer->leave ();
  return buffer->successful;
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

  // A JTST call owns its plan so it can select GPOS lookups between steps.
  auto *plan = hb_shape_plan_create2 (font->face, &buffer->props, features, num_features,
                                      font->coords, font->num_coords, shapers);
  if (plan->key.shaper_func != _hb_ot_shape)
  {
    hb_shape_plan_destroy (plan);
    return false;
  }

  *result = target.minimum <= target.maximum &&
            shape_justified_line (plan, font, buffer, features, num_features, target);
  hb_shape_plan_destroy (plan);
  return true;
}

#endif
