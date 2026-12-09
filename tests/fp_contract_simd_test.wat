(module
  (func (export "f32") (param f32 f32 f32) (result i32)
    local.get 0
    f32x4.splat
    local.get 1
    f32x4.splat
    f32x4.mul
    local.get 2
    f32x4.splat
    f32x4.add
    i32x4.extract_lane 0)
  (func (export "f64") (param f64 f64 f64) (result i64)
    local.get 0
    f64x2.splat
    local.get 1
    f64x2.splat
    f64x2.mul
    local.get 2
    f64x2.splat
    f64x2.add
    i64x2.extract_lane 0)
  ;; A public v128 type pulls SIMDe into the generated header.
  (func (export "identity") (param v128) (result v128)
    local.get 0))
