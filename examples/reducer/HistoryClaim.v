From Stdlib Require Import List.
Require Import History.
(* Keep the public statement separate from the editable proof. *)
Definition accepted_history :
  forall (C S E : Type) (r : C -> S -> Prop)
         (f : C -> E -> C) (g : S -> E -> S) (ok : S -> E -> Prop),
    (forall c s e, r c s -> ok s e -> r (f c e) (g s e)) ->
    forall s es, allowed g ok s es -> forall c, r c s ->
      r (fold_left f es c) (fold_left g es s)
  := @history_refines.
Print Assumptions accepted_history.
