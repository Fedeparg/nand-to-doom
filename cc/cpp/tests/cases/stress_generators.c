// flags:
#define CAT_(a, b) a##b
#define CAT(a, b) CAT_(a, b)
#define STR_(a) #a
#define STR(a) STR_(a)
#define INC_0 1
#define INC_1 2
#define INC_2 3
#define INC_3 4
#define INC_4 5
#define INC_5 6
#define INC_6 7
#define INC_7 8
#define INC_8 9
#define INC_9 10
#define INC_10 11
#define INC_11 12
#define INC_12 13
#define INC_13 14
#define INC_14 15
#define INC_15 16
#define INC_16 17
#define INC_17 18
#define INC_18 19
#define INC_19 20
#define INC_20 21
#define INC_21 22
#define INC_22 23
#define INC_23 24
#define INC_24 25
#define INC_25 26
#define INC_26 27
#define INC_27 28
#define INC_28 29
#define INC_29 30
#define INC_30 31
#define INC_31 32
#define INC_32 33
#define INC_33 34
#define INC_34 35
#define INC_35 36
#define INC_36 37
#define INC_37 38
#define INC_38 39
#define INC_39 40
#define INC_40 41
#define INC_41 42
#define INC_42 43
#define INC_43 44
#define INC_44 45
#define INC_45 46
#define INC_46 47
#define INC_47 48
#define INC_48 49
#define INC_49 50
#define INC_50 51
#define INC_51 52
#define INC_52 53
#define INC_53 54
#define INC_54 55
#define INC_55 56
#define INC_56 57
#define INC_57 58
#define INC_58 59
#define INC_59 60
#define INC_60 61
#define INC_61 62
#define INC_62 63
#define INC_63 64
#define INC(n) CAT(INC_, n)
#define DEC_1 0
#define DEC_2 1
#define DEC_3 2
#define DEC_4 3
#define DEC_5 4
#define DEC_6 5
#define DEC_7 6
#define DEC_8 7
#define DEC_9 8
#define DEC_10 9
#define DEC_11 10
#define DEC_12 11
#define DEC_13 12
#define DEC_14 13
#define DEC_15 14
#define DEC_16 15
#define DEC_17 16
#define DEC_18 17
#define DEC_19 18
#define DEC_20 19
#define DEC_21 20
#define DEC_22 21
#define DEC_23 22
#define DEC_24 23
#define DEC_25 24
#define DEC_26 25
#define DEC_27 26
#define DEC_28 27
#define DEC_29 28
#define DEC_30 29
#define DEC_31 30
#define DEC_32 31
#define DEC_33 32
#define DEC_34 33
#define DEC_35 34
#define DEC_36 35
#define DEC_37 36
#define DEC_38 37
#define DEC_39 38
#define DEC_40 39
#define DEC_41 40
#define DEC_42 41
#define DEC_43 42
#define DEC_44 43
#define DEC_45 44
#define DEC_46 45
#define DEC_47 46
#define DEC_48 47
#define DEC_49 48
#define DEC_50 49
#define DEC_51 50
#define DEC_52 51
#define DEC_53 52
#define DEC_54 53
#define DEC_55 54
#define DEC_56 55
#define DEC_57 56
#define DEC_58 57
#define DEC_59 58
#define DEC_60 59
#define DEC_61 60
#define DEC_62 61
#define DEC_63 62
#define DEC_64 63
#define DEC(n) CAT(DEC_, n)
#define REP_0(m, d)
#define REP_1(m, d) REP_0(m, d) m(0, d)
#define REP_2(m, d) REP_1(m, d) m(1, d)
#define REP_3(m, d) REP_2(m, d) m(2, d)
#define REP_4(m, d) REP_3(m, d) m(3, d)
#define REP_5(m, d) REP_4(m, d) m(4, d)
#define REP_6(m, d) REP_5(m, d) m(5, d)
#define REP_7(m, d) REP_6(m, d) m(6, d)
#define REP_8(m, d) REP_7(m, d) m(7, d)
#define REP_9(m, d) REP_8(m, d) m(8, d)
#define REP_10(m, d) REP_9(m, d) m(9, d)
#define REP_11(m, d) REP_10(m, d) m(10, d)
#define REP_12(m, d) REP_11(m, d) m(11, d)
#define REP_13(m, d) REP_12(m, d) m(12, d)
#define REP_14(m, d) REP_13(m, d) m(13, d)
#define REP_15(m, d) REP_14(m, d) m(14, d)
#define REP_16(m, d) REP_15(m, d) m(15, d)
#define REP_17(m, d) REP_16(m, d) m(16, d)
#define REP_18(m, d) REP_17(m, d) m(17, d)
#define REP_19(m, d) REP_18(m, d) m(18, d)
#define REP_20(m, d) REP_19(m, d) m(19, d)
#define REP_21(m, d) REP_20(m, d) m(20, d)
#define REP_22(m, d) REP_21(m, d) m(21, d)
#define REP_23(m, d) REP_22(m, d) m(22, d)
#define REP_24(m, d) REP_23(m, d) m(23, d)
#define REP_25(m, d) REP_24(m, d) m(24, d)
#define REP_26(m, d) REP_25(m, d) m(25, d)
#define REP_27(m, d) REP_26(m, d) m(26, d)
#define REP_28(m, d) REP_27(m, d) m(27, d)
#define REP_29(m, d) REP_28(m, d) m(28, d)
#define REP_30(m, d) REP_29(m, d) m(29, d)
#define REP_31(m, d) REP_30(m, d) m(30, d)
#define REP_32(m, d) REP_31(m, d) m(31, d)
#define REP_33(m, d) REP_32(m, d) m(32, d)
#define REP_34(m, d) REP_33(m, d) m(33, d)
#define REP_35(m, d) REP_34(m, d) m(34, d)
#define REP_36(m, d) REP_35(m, d) m(35, d)
#define REP_37(m, d) REP_36(m, d) m(36, d)
#define REP_38(m, d) REP_37(m, d) m(37, d)
#define REP_39(m, d) REP_38(m, d) m(38, d)
#define REP_40(m, d) REP_39(m, d) m(39, d)
#define REP_41(m, d) REP_40(m, d) m(40, d)
#define REP_42(m, d) REP_41(m, d) m(41, d)
#define REP_43(m, d) REP_42(m, d) m(42, d)
#define REP_44(m, d) REP_43(m, d) m(43, d)
#define REP_45(m, d) REP_44(m, d) m(44, d)
#define REP_46(m, d) REP_45(m, d) m(45, d)
#define REP_47(m, d) REP_46(m, d) m(46, d)
#define REP_48(m, d) REP_47(m, d) m(47, d)
#define REP_49(m, d) REP_48(m, d) m(48, d)
#define REP_50(m, d) REP_49(m, d) m(49, d)
#define REP_51(m, d) REP_50(m, d) m(50, d)
#define REP_52(m, d) REP_51(m, d) m(51, d)
#define REP_53(m, d) REP_52(m, d) m(52, d)
#define REP_54(m, d) REP_53(m, d) m(53, d)
#define REP_55(m, d) REP_54(m, d) m(54, d)
#define REP_56(m, d) REP_55(m, d) m(55, d)
#define REP_57(m, d) REP_56(m, d) m(56, d)
#define REP_58(m, d) REP_57(m, d) m(57, d)
#define REP_59(m, d) REP_58(m, d) m(58, d)
#define REP_60(m, d) REP_59(m, d) m(59, d)
#define REP_61(m, d) REP_60(m, d) m(60, d)
#define REP_62(m, d) REP_61(m, d) m(61, d)
#define REP_63(m, d) REP_62(m, d) m(62, d)
#define REP_64(m, d) REP_63(m, d) m(63, d)
#define REPEAT(n, m, d) CAT(REP_, n)(m, d)
#define DECL(i, t) t CAT(v, i) = i;
REPEAT(64, DECL, int)
REPEAT(INC(INC(30)), DECL, char)
#define ITEM(i, p) CAT(p, i) STR(i),
{ REPEAT(DEC(DEC(40)), ITEM, name_) }
#define NARG(...) NARG_(__VA_ARGS__, 32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define NARG_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, _17, _18, _19, _20, _21, _22, _23, _24, _25, _26, _27, _28, _29, _30, _31, _32, N, ...) N
#define FE_1(m, x) m(x)
#define FE_2(m, x, ...) m(x) FE_1(m, __VA_ARGS__)
#define FE_3(m, x, ...) m(x) FE_2(m, __VA_ARGS__)
#define FE_4(m, x, ...) m(x) FE_3(m, __VA_ARGS__)
#define FE_5(m, x, ...) m(x) FE_4(m, __VA_ARGS__)
#define FE_6(m, x, ...) m(x) FE_5(m, __VA_ARGS__)
#define FE_7(m, x, ...) m(x) FE_6(m, __VA_ARGS__)
#define FE_8(m, x, ...) m(x) FE_7(m, __VA_ARGS__)
#define FE_9(m, x, ...) m(x) FE_8(m, __VA_ARGS__)
#define FE_10(m, x, ...) m(x) FE_9(m, __VA_ARGS__)
#define FE_11(m, x, ...) m(x) FE_10(m, __VA_ARGS__)
#define FE_12(m, x, ...) m(x) FE_11(m, __VA_ARGS__)
#define FE_13(m, x, ...) m(x) FE_12(m, __VA_ARGS__)
#define FE_14(m, x, ...) m(x) FE_13(m, __VA_ARGS__)
#define FE_15(m, x, ...) m(x) FE_14(m, __VA_ARGS__)
#define FE_16(m, x, ...) m(x) FE_15(m, __VA_ARGS__)
#define FE_17(m, x, ...) m(x) FE_16(m, __VA_ARGS__)
#define FE_18(m, x, ...) m(x) FE_17(m, __VA_ARGS__)
#define FE_19(m, x, ...) m(x) FE_18(m, __VA_ARGS__)
#define FE_20(m, x, ...) m(x) FE_19(m, __VA_ARGS__)
#define FE_21(m, x, ...) m(x) FE_20(m, __VA_ARGS__)
#define FE_22(m, x, ...) m(x) FE_21(m, __VA_ARGS__)
#define FE_23(m, x, ...) m(x) FE_22(m, __VA_ARGS__)
#define FE_24(m, x, ...) m(x) FE_23(m, __VA_ARGS__)
#define FE_25(m, x, ...) m(x) FE_24(m, __VA_ARGS__)
#define FE_26(m, x, ...) m(x) FE_25(m, __VA_ARGS__)
#define FE_27(m, x, ...) m(x) FE_26(m, __VA_ARGS__)
#define FE_28(m, x, ...) m(x) FE_27(m, __VA_ARGS__)
#define FE_29(m, x, ...) m(x) FE_28(m, __VA_ARGS__)
#define FE_30(m, x, ...) m(x) FE_29(m, __VA_ARGS__)
#define FE_31(m, x, ...) m(x) FE_30(m, __VA_ARGS__)
#define FE_32(m, x, ...) m(x) FE_31(m, __VA_ARGS__)
#define FOR_EACH(m, ...) CAT(FE_, NARG(__VA_ARGS__))(m, __VA_ARGS__)
#define FIELD(x) int x; const char *CAT(x, _name) = STR(x);
struct s1 { FOR_EACH(FIELD, f0) };
struct s2 { FOR_EACH(FIELD, f0, f1) };
struct s7 { FOR_EACH(FIELD, f0, f1, f2, f3, f4, f5, f6) };
struct s16 { FOR_EACH(FIELD, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15) };
struct s32 { FOR_EACH(FIELD, f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30, f31) };
#define EMPTY()
#define DEFER(id) id EMPTY()
#define OBSTRUCT(...) __VA_ARGS__ DEFER(EMPTY)()
#define EVAL(...) E1(E1(E1(__VA_ARGS__)))
#define E1(...) E2(E2(E2(__VA_ARGS__)))
#define E2(...) E3(E3(E3(__VA_ARGS__)))
#define E3(...) __VA_ARGS__
#define WHEN_0(...)
#define WHEN_1(...) __VA_ARGS__
#define NOT_ZERO_0 0
#define IS_ZERO(n) CAT(IZ_, n)
#define IZ_0 1
#define IZ_1 0
#define IZ_2 0
#define IZ_3 0
#define IZ_4 0
#define IZ_5 0
#define IZ_6 0
#define IZ_7 0
#define IZ_8 0
#define IZ_9 0
#define IZ_10 0
#define IZ_11 0
#define IZ_12 0
#define IZ_13 0
#define IZ_14 0
#define IZ_15 0
#define IZ_16 0
#define IZ_17 0
#define IZ_18 0
#define IZ_19 0
#define BOOL(n) CAT(B_, IS_ZERO(n))
#define B_0 1
#define B_1 0
#define LOOP(n, m) CAT(WHEN_, BOOL(n))(OBSTRUCT(LOOP_AGAIN)()(DEC(n), m) m(n))
#define LOOP_AGAIN() LOOP
#define SHOW(i) item_##i
EVAL(LOOP(12, SHOW))
LOOP(3, SHOW)
E3(LOOP(3, SHOW))
