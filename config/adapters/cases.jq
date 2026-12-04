def name: type=="string" and length>0;
def names: type=="array" and length>0 and all(.[]; name) and (length==(unique|length));
def indexed: map({key:.id,value:.})|from_entries;
def invalid($why): {outcome:"invalid-report", reason:$why, cases:[], missing:[], extra:[], rebound:[]};
def bindings:
  if has("spec_ids") and has("spec_id") then error("ambiguous spec_id and spec_ids")
  elif has("spec_ids") then .spec_ids else [.spec_id] end;
$inv[0] as $i |
if ($inv|length)!=1 or $i.scope!=$scope or ($i.cases|type)!="array"
   or (all($i.cases[]; (.id|name) and (.requirements|names))|not)
   or ([$i.cases[].id]|length!=(unique|length))
then invalid("invalid approved inventory")
elif length!=1 then invalid("expected one JSON document")
else .[0] as $doc |
if $doc.scope!=$scope or (["complete","partial"]|index($doc.coverage))==null or ($doc.cases|type)!="array"
then invalid("invalid scope, coverage or cases")
elif (all($doc.cases[]; (.id|name) and (bindings|names)
          and (.status|IN("passed","failed","skipped"))) |not)
      or ([$doc.cases[].id]|length!=(unique|length))
then invalid("invalid case, requirement binding, status or duplicate ID")
else ($i.cases|indexed) as $expected | ($doc.cases|indexed) as $seen |
(($expected|keys)-($seen|keys)) as $missing |
(($seen|keys)-($expected|keys)) as $extra |
[$i.cases[] | . as $item | select($seen[.id]!=null)
 | ($seen[.id]|bindings|sort) as $actual | select((.requirements|sort)!=$actual)
 | {id:.id, expected:$item.requirements, actual:$actual}] as $rebound |
[$i.cases[] | . as $item | $seen[.id] as $actual |
 {id:.id, requirements:.requirements, message:($actual.message//null),
  status:(if $actual==null then "missing" elif any($rebound[];.id==$item.id) then "wrong-binding"
          else $actual.status end)}] as $cases |
{coverage:$doc.coverage,missing:$missing,extra:$extra,rebound:$rebound,cases:$cases,
 outcome:(if ($extra|length)>0 or ($rebound|length)>0 or ($doc.coverage=="complete" and ($missing|length)>0)
          then "inventory-mismatch" elif any($cases[];.status=="failed") then "counterexample"
          elif $doc.coverage=="partial" then "partial" elif any($cases[];.status=="skipped") then "skipped"
          else "tested" end)}
end end
