#!/usr/bin/env python3
"""Run the production adapters against the local, pinned inputs, without building."""
import importlib.util
import os
from pathlib import Path
import sys
import tempfile

repo = Path(__file__).resolve().parents[1]
cache = Path(sys.argv[1]).resolve()
up = cache / 'UniXNU'
os.environ['UNIXNU_DEVICE'] = str(repo)
os.environ['YOGA_STORAGE_REFERENCE'] = str(cache / 'storage-reference')
spec = importlib.util.spec_from_file_location('storage', repo/'scripts/build-yoga-usb-storage.py')
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
def ordered(path, *keys):
    data = path.read_text()
    pos = 0
    for key in keys:
        pos = data.index(key, pos) + len(key)
    print('PASS actual adapter output', path.name, len(data))
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    (work/'drivers').mkdir()
    (work/'drivers/ShengUfs').symlink_to(up/'out/feeds/ShengUfs-9dc8c54d')
    m.TREE = work
    m.OUTPUT = work/'generated'
    # Generated data headers are copied, not consumed by the adapters.
    for k in ('YOGA_ISC_HEADER','YOGA_GPU_FW_HEADER'):
        os.environ[k] = __file__
    m.adapt_transport()
    m.adapt_runtime()
    ram = m.OUTPUT/'NativeRamBlock.cpp'
    ram.write_text(m.adapt_ram_block((up/'drivers/RamBlock/NativeRamBlock.cpp').read_text()))
    ordered(ram,'#include <IOKit/storage/IOStorageProtocolCharacteristics.h>',
            '#include <libkern/c++/OSBoolean.h>', '#include "YogaDataStore.h"',
            'if (!IOBlockStorageDevice::start(provider)) return false;',
            'kIOPropertyInternalKey', 'kIOPropertyPhysicalInterconnectTypeVirtual',
            'setProperty(kIOPropertyProtocolCharacteristicsKey, protocol)',
            'setProperty("autodiskmount", kOSBooleanFalse)', 'if (!identified) return false;',
            'if (!isBig || !dataStore.open(', 'return false;', 'native_ram_block_ready = 1;', 'registerService();')
    ordered(m.OUTPUT/'NativeUfs.cpp','#include <libkern/c++/OSBoolean.h>',
            'bool NativeUfsBlock::start (IOService *provider)',
            'setProperty (kIOPropertyProtocolCharacteristicsKey, protocol) &&',
            'setProperty ("autodiskmount", kOSBooleanFalse);',
            'registerService ();')
    ordered(m.OUTPUT/'SourceStorage.cpp','const bool seed','disk->init()', 'disk->attach(provider)', 'disk->start(provider)',
            'yoga_data_finished(started)', 'disk->detach(provider)', 'disk->release()', 'storageDriver->start(provider)', 'start_data_disk(provider);')
    ordered(m.OUTPUT/'NativeUfs.cpp','static void publishThread (void *, wait_result_t)\n{','if (!yogaAllowPublish ())',
            'discardPendingWindow (--gPending)', 'gPendingProvider->release ();', 'return;', 'aux->start (gPendingProvider)',
            'device->start (gPendingProvider)', 'mediaWithUuidExists (uuid, device,', 'IOSleep (100)',
            'ufsPublishRootWindows (operations, gPublicationPlan)', 'result.phase == UfsRootPhase::Complete',
            'yogaRootsPublished ();','gPendingProvider->release ();')
    # Execute the actual emitted service and unwinding code with fake retain counts.
    import subprocess
    src=(m.OUTPUT/'SourceStorage.cpp').read_text()
    start=src.index('static void start_data_disk(')
    service=src[start:src.index('\n}',start)+2]
    src=(m.OUTPUT/'NativeUfs.cpp').read_text()
    start=src.index('static void discardPendingWindow (unsigned index)\n{')
    unwind=src[start:src.index('  NativeUfsBlock *aux =',start)]+'  __builtin_trap();\n}'
    source = (repo/'tests/guard-fixture.cpp.in').read_text().replace('// SERVICE',service).replace('// UNWIND',unwind)
    (work/'test.cpp').write_text(source)
    subprocess.run(['c++','-std=c++17','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    str(work/'test.cpp'),'-o',str(work/'test')],check=True)
    subprocess.run([str(work/'test')],check=True)
