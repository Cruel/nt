court_record_ui = {}

function court_record_ui.present(evidence_id)
  assert(Game.mount_context():signal('present_evidence', { evidence_id = evidence_id }))
end
