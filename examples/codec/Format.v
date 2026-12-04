From Stdlib Require Import List Bool Arith.
Import ListNotations.
Definition encode (urgent : bool) (payload : nat) : list nat :=
  [if urgent then 1 else 0; payload].
Definition decode (wire : list nat) : option (bool * nat) :=
  match wire with
  | [tag; p] => if (tag <=? 1) && (p <? 256)
                then Some (Nat.eqb tag 1, p) else None
  | _ => None
  end.
