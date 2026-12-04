From Stdlib Require Import List.
Require Export Legal.
Import ListNotations.

Section Histories.
  Context {C S E : Type}.
  Variable rel : C -> S -> Prop.
  Variable concrete : C -> E -> C.
  Variable abstract : S -> E -> S.
  Variable legal : S -> E -> Prop.


  Theorem history_refines
    (one_step : forall c s e, rel c s -> legal s e ->
                             rel (concrete c e) (abstract s e)) :
    forall s es, allowed abstract legal s es -> forall c, rel c s ->
      rel (fold_left concrete es c) (fold_left abstract es s).
  Proof.
    intros s es H. induction H as [s | s e es Hl Ha IH].
    - intros c Hr. exact Hr.
    - intros c Hr. simpl. apply IH. apply one_step; assumption.
  Qed.
End Histories.
