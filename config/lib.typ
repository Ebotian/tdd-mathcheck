// The PDF and CLI read the same matrix decision stored by tddmathcheck.
#let report-state = state("spec-report", none)
#let mount(name, content) = (name: name, content: content)
#let review(body) = block(inset: 7pt, stroke: .6pt + luma(170), width: 100%)[*Review* #body]

#let value(x) = if type(x) == array { x.map(str).join(", ") } else { str(x) }
#let spec(id, report: auto, ..args) = context {
  let body = args.pos().at(0, default: none)
  let rep = if report == auto { report-state.get() } else { report }
  let rows = if rep == none or rep.at("matrix", default: none) == none { (:) } else { rep.matrix.at("rows", default: (:)) }
  let row = rows.at(id, default: none)
  block(inset: 6pt, width: 100%, stroke: (left: 2pt + luma(120)))[
    *#id* · #if row == none [Unknown requirement] else [#row.state]
    \ #if body != none { body } else if row != none { row.title }
  ]
}
#let mark(states) = {
  if states.len() == 0 { [—] }
  else if states.contains("counterexample") { [FAIL] }
  else if states.all(s => s=="supported") { [OK] }
  else if states.all(s => s=="outside-profile") { [OUT] }
  else { [OPEN] }
}
#let create_app(title: "System specification", report: none, modules: (), doc) = {
  let rep = if report != none { report } else {
    (
      gate: "unverified",
      meta: (profile: "none", run: "none"),
      counts: (accepted: 0, total: 0),
      problems: ("No verification report loaded.",),
      matrix: none,
      case_groups: (),
      tasks: (),
    )
  }
  report-state.update(rep)
  set page(paper: "a4", margin: 15mm)
  set text(size: 10pt)
  heading(level: 1, title)
  block(width: 100%, inset: 9pt, fill: if rep.gate=="passed" {rgb("#e9f5ee")} else {rgb("#fbe9e7")})[
    *#upper(rep.gate)* · #rep.meta.profile · #rep.counts.accepted / #rep.counts.total tasks accepted
    \ #text(size: 8pt)[Run #rep.meta.run]
  ]
  for p in rep.problems [#p #linebreak()]
  let matrix = rep.matrix
  if matrix != none and "rows" in matrix {
    heading(level: 2, [Requirements × verification tasks])
    let keys = matrix.columns.keys()
    // Print in panels so additional backends cannot squeeze columns off the page.
    for start in range(0, keys.len(), step: 7) {
      let panel = keys.slice(start, calc.min(start+7, keys.len()))
      table(columns: (auto, ..panel.map(x => 1fr)), inset: 3pt, stroke: .4pt + luma(180),
        table.header([Requirement], ..panel.enumerate().map(((i, col)) => [#(start+i+1)])),
        ..matrix.rows.pairs().map(((id,r)) => (
          [#id], ..panel.map(col => mark(r.edges.filter(e => e.task==col).map(e => e.state)))
        )).flatten())
    }
    text(size: 8pt)[OK: supported in scope · FAIL: counterexample · OPEN: evidence outstanding · OUT: outside profile · —: no binding]
    heading(level: 2,[Requirements])
    for (id,row) in matrix.rows.pairs() [
      *#id* · #row.state #if row.required [ · required]
      \ #row.title #linebreak()
    ]
    heading(level: 2,[Verification tasks])
    for (i,id) in keys.enumerate() {
      let col = matrix.columns.at(id)
      let record = rep.tasks.find(r => r.id==id)
      block(breakable: false, above: 3pt)[
        *#(i+1). #id* · #col.outcome
        \ #col.edges.map(e => e.requirement).dedup().join(", ") · #col.method
        \ #text(size: 8pt)[#col.scope.pairs().map(((k,v)) => k.replace("_"," ")+" = "+value(v)).join(" · ")]
        #if record!=none and record.at("origin", default: none)!=none and record.at("observed_at", default: none)!=none [
          \ #text(size: 8pt)[#record.source · #record.origin · observed #record.observed_at]
        ]
      ]
    }
  }
  heading(level: 2, [Case observations])
  if rep.case_groups.len()==0 { [Not applicable for this profile.] }
  for g in rep.case_groups {
    let a = g.assessment
    [*#g.id* · #g.outcome]
    if a!=none {
      let cases = a.cases
      [ · #cases.filter(c=>c.status=="passed").len() / #cases.len() approved cases observed passing]
      for c in cases.filter(c=>c.status!="passed") [\ #c.id · #c.status #if c.message!=none [· #c.message]]
      for k in ("missing","extra","rebound") {
        if a.at(k).len()>0 [\ #k: #a.at(k).map(repr).join(", ")]
      }
    }
    parbreak()
  }
  for m in modules { m.content }
  doc
}
