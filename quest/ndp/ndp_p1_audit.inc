// RC-P1 audit-gate fix (the rule quest/ndp/ndp_rc.h quest_ndp::P1AuditCounts): the gate term kP1Audit of a holder
// visit -- a binding audit counts the visit's in-frame source, so a later old-path reuse of it (previous / cache
// naming the source after the alias, the holder after the lazy fill's in-frame hit) would be counted by one run and
// not the other. Included after quest/nfg/n2_cvars.inc and quest/deferred/nd_bcr.inc (both states complete here).
// Wholly RC: called only from NdpP1Visit (bit 1). Returns the mask of the audits that count the source (0: none);
// `scanned` adds the audit entries read (c1rc p1_audit_scan).
uint8_t Gta4NativeGraphicsSystem::NdpP1AuditCounts(const NativeCommand& source, uint64_t& scanned) const {
  const NdBcrState* const bcr = nd_bcr_.get();
  const N2State* const n2 = n2_.get();
  return quest_ndp::P1AuditCounts(&source, n2_mat_audit_, n2 ? &n2->bound : nullptr, bcr ? &bcr->audit : nullptr,
                                  bcr ? &bcr->items : nullptr, bcr ? bcr->count : 0u, &scanned);
}
