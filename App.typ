#import "config/lib.typ": create_app, mount
#let hello = include "src/hello/hello.spec.typ"

#show: create_app.with(
  title: "System Specification",
  report: json(".build/merged.json"),
  modules: (
    mount("hello", hello),
  ),
)
