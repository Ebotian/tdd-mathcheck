CBMC 6.11.0 的生产替换函数变异实验

把目标模块的赋值改成位或累加，保持 harness 与其他源码一致。运行

```sh
cp examples/reducer/check.cpp verification/mutant/check.cpp
(cd verification/mutant && cbmc check.cpp --cpp11 --unwind 5 --unwinding-assertions --trace --json-ui)
```

退出码为 10。捆绑的 properties.json 中，目标为模块 3，旧清单为 64，新清单为 159，错误函数产生 223。断言 target exact 失败。位 6 对应的已删除用例仍然存在。
