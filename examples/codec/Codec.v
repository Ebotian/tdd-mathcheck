From Stdlib Require Import List Bool Arith.
Require Export Format.
Theorem roundtrip : forall b p, p < 256 -> decode (encode b p) = Some (b,p).
Proof.
  intros b p Hp. apply Nat.ltb_lt in Hp.
  destruct b; simpl; now rewrite Hp.
Qed.
