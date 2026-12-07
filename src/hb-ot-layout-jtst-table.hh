/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 */

#ifndef HB_OT_LAYOUT_JTST_TABLE_HH
#define HB_OT_LAYOUT_JTST_TABLE_HH

#include "hb-open-type.hh"
#include "hb-ot-layout-gpos-table.hh"


#define HB_OT_TAG_JTST HB_TAG ('J', 'T', 'S', 'T')

namespace OT {

typedef IndexArray JtstLookupList;

struct JtstAfterGsub
{  

  const JtstLookupList &get_lookups () const { return lookupList; }

  bool sanitize (hb_sanitize_context_t *c) const
  {
    TRACE_SANITIZE (this);
    return_trace (lookupList.sanitize (c));
  }

  protected:  
  JtstLookupList lookupList;
};

struct JtstStep
{
  bool isSubtitution () const { return (flags & 1); }

  const JtstLookupList &get_lookups () const { return lookupList; }

  bool sanitize (hb_sanitize_context_t *c) const
  {
    TRACE_SANITIZE (this);
    return_trace (c->check_struct (this) && lookupList.sanitize (c));
  }

  protected:
  HBUINT32 flags;
  JtstLookupList lookupList;

  public:
  DEFINE_SIZE_MIN (4);
};

struct JtstSteps : List16OfOffset16To<JtstStep>
{
  bool sanitize (hb_sanitize_context_t *c,
		 const Record_sanitize_closure_t * = nullptr) const
  {
    TRACE_SANITIZE (this);
    return_trace (List16OfOffset16To<JtstStep>::sanitize (c));
  }
};


struct JTST
{
  static constexpr hb_tag_t tableTag = HB_OT_TAG_JTST;

  const JtstSteps& get_stretch_steps () const { return this + stretchSteps; }
  const JtstSteps &get_shrink_steps () const { return this + shrinkSteps; }
  const JtstAfterGsub &get_after_gsub () const
  {
    return this + afterGsubLookups;
  }

  bool sanitize (hb_sanitize_context_t *c) const
  {
    TRACE_SANITIZE (this);
    return_trace (version.sanitize (c)
      && likely (version.major == 1)
      && stretchSteps.sanitize (c, this)
      && shrinkSteps.sanitize (c, this)
      && afterGsubLookups.sanitize (c, this));
  }

  protected:
  FixedVersion<> version; /* Version of the JTST table--initially set
			   * to 0x00010000u */

  Offset16To<JtstSteps> stretchSteps;
  Offset16To<JtstSteps> shrinkSteps;
  Offset16To<JtstAfterGsub> afterGsubLookups;


  public:
    DEFINE_SIZE_STATIC (10);
};

} /* namespace OT */

#endif /* HB_OT_LAYOUT_JTST_TABLE_HH */
