#pragma once
// 고정 폭 정수 별칭 (Base 모듈). Axiontela 의 이름을 그대로 쓴다 — 다시 정의하지 않는다.
//
// ABI: 모든 선언은 inline namespace `nexoryta::abi_v<MAJOR>_<MINOR>` 안에 있다 (base/Version.hpp).
// 새 헤더는 이 파일을 include 하고 `namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {` 로 연다.

#include <axiontela/base/Types.hpp>

#include <nexoryta/base/Version.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

using axiontela::f32;
using axiontela::f64;
using axiontela::i16;
using axiontela::i32;
using axiontela::i64;
using axiontela::i8;
using axiontela::u16;
using axiontela::u32;
using axiontela::u64;
using axiontela::u8;
using axiontela::usize;

} // namespace nexoryta
