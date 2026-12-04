From Stdlib Require Import List.
Import ListNotations.
Section Paths.
  Context {S E : Type}.
  Variable abstract : S -> E -> S.
  Variable legal : S -> E -> Prop.
  Inductive allowed : S -> list E -> Prop :=
  | done : forall s, allowed s []
  | step : forall s e es,
      legal s e -> allowed (abstract s e) es -> allowed s (e :: es).
End Paths.
