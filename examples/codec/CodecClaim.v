Require Import Codec.
Definition accepted_roundtrip :
  forall (b : bool) (p : nat), p < 256 -> decode (encode b p) = Some (b,p)
  := roundtrip.
Print Assumptions accepted_roundtrip.
