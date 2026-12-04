"""Exercise 65816 emulation reset, native code and bank isolation through vTW."""

import test_vtw


if __name__ == "__main__":
    test_vtw.OUT_DIR = test_vtw.ROOT / "build/vtw_native_65816"
    test_vtw.BENCHES = [case for case in test_vtw.BENCHES if case[0] in {"tb_vtw_native_65816", "tb_onee_65816_turbo"}]
    raise SystemExit(test_vtw.main())
