#!/usr/bin/env python3
"""Run the pinned XnuPrelink with QVANISE arm64e 16 KiB kernel ABI subtype fix for iPadOS 27 (24A446)."""
import json
import os
from pathlib import Path
import runpy
import sys
import types

tree = Path(__file__).resolve().parents[1]
kit = Path("/root/unixnuPad/tools/xnuprelink")
if not (kit / "fileset_segmented.py").is_file():
    kit = tree / "kits/XnuPrelink"
sys.path.insert(0, str(kit))
path = kit / "fileset_segmented.py"
source = path.read_text()

record = tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/startup.o.json"
compile_args = json.loads(record.read_text().rstrip().removesuffix(","))["arguments"]
required = {"-mkernel", "-fptrauth-function-pointer-type-discrimination", "-fptrauth-block-descriptor-pointers"}
board_defines = {arg[2:] for arg in compile_args if arg.startswith("-D") and len(arg) > 2}
board_defines.update(value for flag, value in zip(compile_args, compile_args[1:]) if flag == "-D")
if (not required <= set(compile_args) or "XNU_BOARD_QVANISE=1" not in board_defines
        or not any(arg.startswith("--target=arm64e-apple-") for arg in compile_args)):
    raise SystemExit("The native QVANISE kernel requires verified arm64e kernel compile options")

header_anchor = "        # corecrypto authenticates the relocated __text bytes in a fileset.\n"
kernel_subtype = '''        subtype, = struct.unpack_from('<I', self.data, self.fileoff + 8)
        collection_subtype, = struct.unpack_from('<I', self.cache.data, 8)
        if collection_subtype != 0xc0000002 or subtype not in (0x80000002, collection_subtype):
            raise ValueError(f'Unexpected QVANISE arm64e kernel ABI version: {hex(subtype)} vs {hex(collection_subtype)}')
        struct.pack_into('<I', self.data, self.fileoff + 8, collection_subtype)
        self.report['native_kernel_input_cpu_subtype'] = hex(subtype)
        self.report['native_kernel_member_cpu_subtype'] = hex(collection_subtype)
'''
guard = '''        if not any(s['name'] == '__fips_hmacs' for s in self.native.sections):
            names = {name for values in self.native.symbols().values() for name in values}
            if any('fipspost' in name or 'corecrypto_kext_start' in name for name in names):
                raise ValueError('Native crypto code has no FIPS integrity field')
            if self.closure is not None and 'com.apple.kec.corecrypto' not in self.closure:
                raise ValueError('Prelinked mode requires the original crypto provider')
            if 'com.apple.kec.corecrypto' not in self.cache.entries:
                raise ValueError('Original crypto provider missing from kernelcache')
            self.report['native_crypto_provider'] = 'absent; retained original provider'
            return
'''
assert source.count(header_anchor) == 1
module = types.ModuleType("fileset_segmented")
module.__file__ = str(path)
sys.modules[module.__name__] = module
patched = source.replace(header_anchor, kernel_subtype + guard + header_anchor, 1)
exec(compile(patched, str(path), "exec"), module.__dict__)

# Support an unstripped Apple MH_FILESET kernelcache (e.g. 26C62) as --fileset-reference
# so Linux-built arm64e kernels get full Apple-clang/LTO PAC-diversity & KPI symbol bridging.
match_path = kit / "fileset_match.py"
match_src = match_path.read_text()
old_native_load = """    native_image = Image(native_data)
    native = Side(native_image, native_image.fixups(), native_image.mapped())"""
new_native_load = """    native_image = Image(native_data)
    if entry_name in native_image.entries:
        _, nat_at = native_image.entries[entry_name]
        nat_entry = Image(native_data, nat_at)
        native = Side(nat_entry, native_image.fixups(), nat_entry.mapped())
    else:
        native = Side(native_image, native_image.fixups(), native_image.mapped())"""
assert match_src.count(old_native_load) == 1
match_src = match_src.replace(old_native_load, new_native_load, 1)

old_ref_load = """        reference_image = Image(reference_data)
        reference = Side(reference_image, reference_image.fixups(), reference_image.mapped())"""
new_ref_load = """        reference_image = Image(reference_data)
        if entry_name in reference_image.entries:
            _, ref_at = reference_image.entries[entry_name]
            ref_entry = Image(reference_data, ref_at)
            reference = Side(ref_entry, reference_image.fixups(), ref_entry.mapped())
        else:
            reference = Side(reference_image, reference_image.fixups(), reference_image.mapped())"""
assert match_src.count(old_ref_load) == 1
match_src = match_src.replace(old_ref_load, new_ref_load, 1)

old_acc = "        accepted = {'shape', 'pac-checked-shape', 'reference-shape', 'reviewed'}"
new_acc = "        accepted = {'shape', 'pac-checked-shape', 'reference-shape', 'reviewed', 'string', 'vtable', 'calls', 'call-sites', 'data-users', 'metaclass-getter', 'metaclass-vtable', 'vtable-user'}"
assert match_src.count(old_acc) == 1
match_src = match_src.replace(old_acc, new_acc, 1)

# Deterministic vnop_*_desc matcher: any data target whose +8 fixup points to "vnop_<name>"
# binds directly to native symbol "_vnop_<name>_desc".
old_slots_call = "    print(f'data slots: {matcher.pair_data_slots(targets, data)},"
new_slots_call = """    vnop_bound = 0
    _nat_data_syms = {}
    for _addr, _names in matcher.native.symbol_names.items():
        if not matcher.native.in_exec(_addr):
            for _nm in _names:
                _nat_data_syms.setdefault(_nm, set()).add(_addr)
    for _t in sorted(targets):
        if _t in data or matcher.original.in_exec(_t):
            continue
        _fx = matcher.original.fixups.get(_t + 8)
        if not _fx:
            continue
        try:
            _raw_s = matcher.original.image.read(_fx[0], 48).split(b'\\0', 1)[0]
            if _raw_s.startswith(b'vnop_') and all(32 <= _b < 127 for _b in _raw_s):
                _sym = '_' + _raw_s.decode('ascii') + '_desc'
                _cands = _nat_data_syms.get(_sym, ())
                if len(_cands) == 1:
                    data[_t] = (next(iter(_cands)), 'vnop-desc')
                    vnop_bound += 1
        except Exception:
            pass
    if vnop_bound:
        print(f'vnop descriptors: {vnop_bound}')
    print(f'data slots: {matcher.pair_data_slots(targets, data)},"""
assert match_src.count(old_slots_call) == 1
match_src = match_src.replace(old_slots_call, new_slots_call, 1)

# Optional second reference (16 KiB arm64e iOS RELEASE mach.release) applied AFTER string/PAC anchors
# so it fills iOS-specific IOKit vtables & __DATA/__common without disturbing 26C62/string anchors.
old_ref_block = """    if reference_data is not None:
        # Pure-leaf binds carry behaviour, not identity, so the naming reference must not use them.
        reference_pairing = match_images(raw, reference_data, entry_name, max_rounds, pure_leaves=False)
        reference_image = Image(reference_data)
        if entry_name in reference_image.entries:
            _, ref_at = reference_image.entries[entry_name]
            ref_entry = Image(reference_data, ref_at)
            reference = Side(ref_entry, reference_image.fixups(), ref_entry.mapped())
        else:
            reference = Side(reference_image, reference_image.fixups(), reference_image.mapped())
        print(f'reference symbol anchors: {matcher.anchor_reference(reference, reference_pairing)}')
        print(f'reference order anchors: {matcher.anchor_reference_order(reference, reference_pairing)}')"""
new_ref_block = """    extra_ref_pair = None
    extra_ref_side = None
    if reference_data is not None:
        # Pure-leaf binds carry behaviour, not identity, so the naming reference must not use them.
        reference_pairing = match_images(raw, reference_data, entry_name, max_rounds, pure_leaves=False)
        reference_image = Image(reference_data)
        if entry_name in reference_image.entries:
            _, ref_at = reference_image.entries[entry_name]
            ref_entry = Image(reference_data, ref_at)
            reference = Side(ref_entry, reference_image.fixups(), ref_entry.mapped())
        else:
            reference = Side(reference_image, reference_image.fixups(), reference_image.mapped())
        print(f'reference symbol anchors: {matcher.anchor_reference(reference, reference_pairing)}')
        print(f'reference order anchors: {matcher.anchor_reference_order(reference, reference_pairing)}')"""
assert match_src.count(old_ref_block) == 1
match_src = match_src.replace(old_ref_block, new_ref_block, 1)

old_rev_line = "    print(f'reviewed anchors: {matcher.anchor_reviewed(inputs)}')"
new_rev_line = """    print(f'reviewed anchors: {matcher.anchor_reviewed(inputs)}')
    # Verified 24A446 KPI function identities (pinned to 24A446 SHA-256) bridging Apple-LTO vs Linux clang-24
    if inputs['kernelcache_sha256'] == '38e6d9fa5f789b8228f4617ef4c6d2a3fd8ab564abdc9b62920f1db53fc1780a':
        _pinned_24a446_fns = {
            0xfffffe000ad882b8: '_task_update_physical_writes',
            0xfffffe000ae3d5e4: '_mach_vm_pressure_level_monitor',
            0xfffffe000aec096c: '_IOSimpleLockTryLock',
            0xfffffe000aed453c: '__get_commpage_priv_address',
            0xfffffe000af05220: '_fs_buffer_cache_gc_register',
            0xfffffe000af053cc: '_fs_buffer_cache_gc_unregister',
            0xfffffe000af07990: '_vnode_setmultipath',
            0xfffffe000af1581c: '_cluster_unlock_direct_read',
            0xfffffe000af2535c: '_vfs_getvfs_with_vfsops',
            0xfffffe000af25488: '_vfs_getnewfsid',
            0xfffffe000af267a4: '_vfs_mountedon',
            0xfffffe000af294f0: '_vnode_writecount',
            0xfffffe000af295b0: '_vnode_iocount',
            0xfffffe000af2e308: '_vfs_setlocklocal',
            0xfffffe000af5566c: '_vfs_setflags',
            0xfffffe000af55710: '_vfs_clearflags',
            0xfffffe000af55c3c: '_vfs_setextendedsecurity',
            0xfffffe000af55cd4: '_vfs_setmntsystem',
            0xfffffe000af55f38: '_vfs_setnoswap',
            0xfffffe000af56250: '_vfs_setfsprivate',
            0xfffffe000af56aec: '_vfs_fsremove',
            0xfffffe000af574f8: '_vfs_setsnapshotmntflags',
            0xfffffe000af57d30: '_vnode_setnoreadahead',
            0xfffffe000af58070: '_vnode_setnoflush',
            0xfffffe000af59818: '_vnode_getbackingvnode',
            0xfffffe000af734e4: '_decmpfs_validate_compressed_file',
            0xfffffe000ad4e7d0: '_ml_io_read16',
            0xfffffe000af75940: '_decmpfs_decompress_file',
            0xfffffe000afacba8: '_ifnet_dequeue_service_class',
            0xfffffe000aface6c: '_ifnet_dequeue_multi',
            0xfffffe000afad074: '_ifnet_dequeue_multi_bytes',
            0xfffffe000afad27c: '_ifnet_dequeue_service_class_multi',
            0xfffffe000afff320: '_ifmaddr_address',
            0xfffffe000b216b4c: '_ktriage_register_subsystem_strings',
            0xfffffe000b216c2c: '_ktriage_unregister_subsystem_strings',
            0xfffffe000b2242a0: '_kauth_cred_getgid',
            0xfffffe000b224480: '_kauth_cred_ismember_gid',
            0xfffffe000b226994: '_csblob_get_base_offset',
            0xfffffe000b2269a0: '_csblob_get_size',
            0xfffffe000b2269ac: '_csblob_get_addr',
            0xfffffe000b226bec: '_csblob_get_flags',
            0xfffffe000b2461ec: '_ctl_name_by_id',
            0xfffffe000b25e27c: '_persona_put',
            0xfffffe000b25f7e0: '_persona_get_type',
            0xfffffe000b267104: '_proc_is_translated',
            0xfffffe000b26733c: '_proc_use_alternative_symlink_ea',
            0xfffffe000b26734c: '_proc_is_rsr',
            0xfffffe000b2a405c: '_get_lockdown_mode_state',
            0xfffffe000b2b94d4: '_ttioctl',
            0xfffffe000b3d1700: '_bdevsw_add',
            0xfffffe000b3d1894: '_bdevsw_remove',
            0xfffffe000b431200: '__ZN9IOService20SetProperties_InvokeE5IORPCP15OSMetaClassBasePFiS2_P12OSDictionaryE',
            0xfffffe000b441abc: '_IOMallocDataShareable',
            0xfffffe000b441b08: '_IOMallocZeroDataShareable',
            0xfffffe000b49ca10: '__ZN10IOWorkLoop18setMaximumLockTimeEyj',
            0xfffffe000b49d4dc: '__ZN13IOEventSource8openGateEv',
            0xfffffe000b49d50c: '__ZN13IOEventSource9closeGateEv',
            0xfffffe000b49d56c: '__ZN13IOEventSource9sleepGateEPvj',
            0xfffffe000b4f8654: '__ZN10IOReporter15configureReportEP19IOReportChannelListjPvS2_',
            0xfffffe000b55651c: '__ZN14IOPMrootDomain17createPMAssertionEyjP9IOServicePKc',
        }
        _pf_cnt = 0
        for _oa, _sym in _pinned_24a446_fns.items():
            _na = matcher.native.named_functions.get(_sym)
            if _na is not None:
                _pf_cnt += matcher.bind(_oa, _na, 'reviewed')
        print(f'reviewed 24A446 fn anchors: {_pf_cnt}')"""
assert match_src.count(old_rev_line) == 1
match_src = match_src.replace(old_rev_line, new_rev_line, 1)

old_pac_line = "    print(f'PAC checked shape anchors: {matcher.anchor_checked_shapes()}')"
new_pac_line = """    print(f'PAC checked shape anchors: {matcher.anchor_checked_shapes()}')
    # Strict unanimous same-length kext-to-kext bridge when reference_data is an Apple MH_FILESET (e.g. 26C62):
    # matches identical kext functions across shared Apple kexts and transfers their GOT/auth-stub kernel calls.
    if reference_data is not None and entry_name in reference_image.entries:
        import struct as _st
        from collections import Counter as _Ctr, defaultdict as _dd
        _rc = reference_image
        _rfix = _rc.fixups()
        _rk_ranges = reference.mapped
        _in_rk = lambda _a: any(_b <= _a < _e for _b, _e in _rk_ranges)
        _ok_ranges = entry.mapped()
        _in_ok = lambda _a: any(_b <= _a < _e for _b, _e in _ok_ranges)
        def _res_ref(_t, _fx, _im):
            if _t in _fx:
                return _fx[_t][0]
            try:
                _w0, _w1, _ = _st.unpack_from('<III', _im.read(_t, 12))
                if (_w0 & 0x9f00001f) == 0x90000011 and (_w1 & 0xffc003ff) == 0x91000231:
                    _imm = (((_w0 >> 5) & 0x7ffff) << 2) | ((_w0 >> 29) & 3)
                    if _imm & (1 << 20): _imm -= (1 << 21)
                    _got = (_t & ~0xfff) + (_imm << 12) + ((_w1 >> 10) & 0xfff)
                    if _got in _fx:
                        return _fx[_got][0]
            except Exception:
                pass
            return _t
        _kvotes = _dd(_Ctr)
        _focus_k = {
            'com.apple.AppleFSCompression.AppleFSCompressionTypeZlib',
            'com.apple.driver.AppleARMPlatform', 'com.apple.driver.AppleARMWatchdogTimer',
            'com.apple.driver.AppleAudioClockLibs', 'com.apple.driver.AppleEffaceableStorage',
            'com.apple.driver.AppleIISController', 'com.apple.driver.AppleM2ScalerCSCDriver',
            'com.apple.driver.AppleMobileFileIntegrity', 'com.apple.driver.ApplePMGR',
            'com.apple.driver.IODARTFamily', 'com.apple.filesystems.apfs',
            'com.apple.iokit.CoreAnalyticsFamily', 'com.apple.iokit.IOAVFamily',
            'com.apple.iokit.IOAudio2Family', 'com.apple.iokit.IOCECFamily',
            'com.apple.iokit.IOCryptoAcceleratorFamily', 'com.apple.iokit.IOGPUFamily',
            'com.apple.iokit.IOHDCPFamily', 'com.apple.iokit.IOMobileGraphicsFamily',
            'com.apple.iokit.IOReportFamily', 'com.apple.iokit.IOSlowAdaptiveClockingFamily',
            'com.apple.iokit.IOStorageFamily', 'com.apple.iokit.IOSurface',
            'com.apple.kec.Libm', 'com.apple.kec.corecrypto',
            'com.apple.kext.AppleMatch', 'com.apple.kext.CoreTrust',
            'com.apple.security.AppleImage4', 'com.apple.security.sandbox',
            'com.apple.iokit.IOHIDFamily', 'com.apple.iokit.IOHIDEventDriver',
            'com.apple.driver.AppleHIDALSService', 'com.apple.driver.AppleHIDKeyboard',
            'com.apple.driver.AppleTopCaseHIDEventDriver',
            'com.apple.driver.AppleUSBXDCI', 'com.apple.driver.usb.AppleUSBXHCI',
            'com.apple.driver.AppleUSBAudio', 'com.apple.driver.AppleUSBCardReader',
            'com.apple.driver.AppleUSBMassStorageInterfaceNub', 'com.apple.iokit.IOUSBMassStorageDriver',
            'com.apple.driver.usb.IOUSBHostHIDDevice', 'com.apple.driver.usb.AppleUSBHostBillboardDevice',
            'com.apple.driver.usb.AppleUSBHostDeviceSupport', 'com.apple.driver.AppleUSBDeviceMux',
            'com.apple.driver.AppleUSBDeviceNCM', 'com.apple.driver.AppleUSBEthernetHost',
            'com.apple.driver.usb.networking', 'com.apple.driver.usb.cdc',
            'com.apple.driver.usb.cdc.acm', 'com.apple.driver.usb.cdc.ecm',
            'com.apple.driver.usb.cdc.ncm', 'com.apple.driver.usb.ethernet.asix',
            'com.apple.driver.usb.serial', 'com.apple.iokit.IOUserEthernet',
            'com.apple.iokit.IOUSBHostFamily', 'com.apple.iokit.IOUSBDeviceFamily',
            'com.apple.iokit.IONetworkingFamily', 'com.apple.driver.usb.AppleUSBHub',
            'com.apple.driver.usb.AppleUSBHostCompositeDevice',
            'com.apple.iokit.IOSCSIArchitectureModelFamily',
            'com.apple.iokit.IOSCSIBlockCommandsDevice',
            'com.apple.iokit.IOSerialFamily', 'com.apple.iokit.IOPCIFamily',
        }
        _shared_k = sorted((_focus_k & set(cache.entries) & set(_rc.entries)) - {entry_name})
        for _kn in _shared_k:
            try:
                _, _a1 = cache.entries[_kn]; _e1 = Image(raw, _a1)
                _, _a2 = _rc.entries[_kn]; _e2 = Image(reference_data, _a2)
                _s1 = Side(_e1, fixups, _e1.mapped())
                _s2 = Side(_e2, _rfix, _e2.mapped())
            except Exception:
                continue
            _by_d = _dd(list)
            for _fa, _inf in _s2.checked_functions.items():
                _by_d[(_inf['digest'], _inf['length'])].append(_fa)
            for _fa1, _inf1 in _s1.checked_functions.items():
                _cands = _by_d.get((_inf1['digest'], _inf1['length']), ())
                if len(_cands) != 1:
                    continue
                _inf2 = _s2.checked_functions[_cands[0]]
                _m2c = {_off: _res_ref(_t, _rfix, _e2) for _off, _t in _inf2['calls']}
                for _off, _t1 in _inf1['calls']:
                    _t1 = _res_ref(_t1, fixups, _e1)
                    if _in_ok(_t1) and _t1 not in matcher.pairs and _off in _m2c:
                        _t2 = _m2c[_off]
                        if _in_rk(_t2):
                            _nm, _add = reference.name_at(_t2)
                            if _nm and _add == 0:
                                _kvotes[_t1][_nm] += 1
        _kbound = 0
        for _o, _ctr in _kvotes.items():
            if len(_ctr) == 1:
                _nm = next(iter(_ctr))
                _nt = matcher.native.named_functions.get(_nm)
                if _nt is not None:
                    _kbound += matcher.bind(_o, _nt, 'kext-bridge')
        print(f'kext-bridge function anchors: {_kbound}')
    if reference_data is not None:
        extra_ref_path = os.environ.get('IPADOS27_EXTRA_REFERENCE')
        if extra_ref_path and Path(extra_ref_path).is_file():
            extra_bytes = Path(extra_ref_path).read_bytes()
            extra_ref_pair = match_images(raw, extra_bytes, entry_name, max_rounds, pure_leaves=False)
            extra_img = Image(extra_bytes)
            extra_ref_side = Side(extra_img, extra_img.fixups(), extra_img.mapped())
            print(f'extra-ref symbol anchors: {matcher.anchor_reference(extra_ref_side, extra_ref_pair)}')"""
assert match_src.count(old_pac_line) == 1
match_src = match_src.replace(old_pac_line, new_pac_line, 1)

old_ref_data = """    if reference_data is not None:
        print(f'reference data names: {matcher.reference_data(reference, reference_pairing, targets, data)}')"""
new_ref_data = """    # Pinned 24A446 data identities verified against 26C62 kext references & layout
    if inputs['kernelcache_sha256'] == '38e6d9fa5f789b8228f4617ef4c6d2a3fd8ab564abdc9b62920f1db53fc1780a':
        _pinned_24a446_data = {
            0xfffffe0007e00ad8: '_PAGE_SHIFT_CONST',
            0xfffffe0007ecb418: '__ZN9IOCommand9metaClassE',
            0xfffffe0007ed5408: '__ZN15IORegistryEntry9metaClassE',
            0xfffffe0007f06ef0: '__ZTV9IOService',
            0xfffffe0007f07698: '__ZN24IOBufferMemoryDescriptor9metaClassE',
            0xfffffe000b890bc8: '_iftovt_tab',
            0xfffffe000b927dcc: '_rootdev',
            0xfffffe000b929668: '_gIONameMatchedKey',
            0xfffffe000b9296e8: '_gIOKitDebugKey',
            0xfffffe000b929a60: '__ZN6IOPMGR10gMetaClassE',
            0xfffffe000b92a000: '_gIOPlatformSleepActionKey',
            0xfffffe000b92a008: '_gIOPlatformQuiesceActionKey',
            0xfffffe000b92a010: '_gIOPlatformActiveActionKey',
            0xfffffe000b92a018: '_gIOPlatformHaltRestartActionKey',
            0xfffffe000b92a020: '_gIOPlatformPanicActionKey',
            0xfffffe000b92ab08: '_gIOPublishNotification',
            0xfffffe000b92ab10: '_gIOFirstPublishNotification',
            0xfffffe000b92ab18: '_gIOFirstMatchNotification',
        }
        _nat_d = {}
        for _a, _ns in matcher.native.symbol_names.items():
            if not matcher.native.in_exec(_a):
                for _n in _ns:
                    _nat_d.setdefault(_n, set()).add(_a)
        _p_cnt = 0
        for _oa, _sym in _pinned_24a446_data.items():
            if _oa not in data and len(_nat_d.get(_sym, ())) == 1:
                data[_oa] = (next(iter(_nat_d[_sym])), 'reviewed')
                _p_cnt += 1
        print(f'reviewed 24A446 data anchors: {_p_cnt}')
    if reference_data is not None:
        print(f'reference data names: {matcher.reference_data(reference, reference_pairing, targets, data)}')
        if extra_ref_side is not None:
            print(f'extra-ref data names: {matcher.reference_data(extra_ref_side, extra_ref_pair, targets, data)}')"""
assert match_src.count(old_ref_data) == 1
match_src = match_src.replace(old_ref_data, new_ref_data, 1)

match_mod = types.ModuleType("fileset_match")
match_mod.__file__ = str(match_path)
sys.modules[match_mod.__name__] = match_mod
exec(compile("import os\n" + match_src, str(match_path), "exec"), match_mod.__dict__)

runpy.run_path(str(kit / "emit_prelink.py"), run_name="__main__")
