(module
  (func (export "f32") (param f32 f32 f32) (result i32)
    local.get 0
    local.get 1
    f32.mul
    local.get 2
    f32.add
    i32.reinterpret_f32)
  (func (export "f64") (param f64 f64 f64) (result i64)
    local.get 0
    local.get 1
    f64.mul
    local.get 2
    f64.add
    i64.reinterpret_f64))
