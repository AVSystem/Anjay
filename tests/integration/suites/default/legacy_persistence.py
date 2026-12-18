# -*- coding: utf-8 -*-
#
# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

import os
import shutil
import tempfile

from framework.lwm2m_test import *


DATA_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..',
                                     'data', 'legacy_persistence'))


class LegacyPersistence:
    class Test(test_suite.Lwm2mSingleServerTest, test_suite.Lwm2mDmOperations):
        AUTO_DEREGISTER = True
        REQUIRED_FEATURES = ()
        ATTRIBUTES = (('/3', ('pmin=2', 'pmax=60')),
                      ('/3/0', ('pmin=3', 'pmax=60')),
                      ('/3/0/0', ('pmin=3', 'pmax=45')))

        def _start_demo(self, cmdline_args, **kwargs):
            self._last_start_demo_args = cmdline_args
            return super()._start_demo(cmdline_args, **kwargs)

        def cert_file(self, name):
            path = os.path.join(DATA_DIR, 'saved_certs', self._variant, name)
            self.assertTrue(os.path.isfile(path),
                            'Missing test credential %s; run generate.py with the old demo' % path)
            return path

        def setUp(self):
            for feature in ['ANJAY_WITH_LWM2M11',
                            'AVS_COMMONS_WITH_AVS_PERSISTENCE',
                            'AVS_COMMONS_STREAM_WITH_FILE',
                            'ANJAY_WITH_RESTORE_LEGACY_STATE_API',
                            'ANJAY_WITH_ATTR_STORAGE',
                            'ANJAY_WITH_MODULE_ACCESS_CONTROL',
                            ]:
                self.skipIfFeatureStatus(feature + ' = OFF', feature + ' disabled')
            for feature in self.REQUIRED_FEATURES:
                if not self.isFeatureEnabled(feature):
                    self.skipTest(feature + ' disabled')
            # TODO: EMB#5885: Remove this once new persistence works with standalone objects
            self.skipIfFeatureStatus('WITH_DEMO_USE_STANDALONE_OBJECTS = ON',
                                     'Legacy import requires built-in objects')

            self._variant = 'base'

            self._new_persistence_dir = self.make_persistence_dir()

            self._legacy_dir = tempfile.TemporaryDirectory()
            self.addCleanup(self._legacy_dir.cleanup)
            for suffix, filename in (('.dm', 'dm_persistence'),
                                     ('.attrs', 'attr_storage_persistence')):
                source = os.path.join(DATA_DIR, 'saved_persistence',
                                      self._variant, self.FIXTURE + suffix)
                self.assertTrue(os.path.isfile(source),
                                'Missing legacy file %s; run generate.py with the old demo' % source)
                shutil.copyfile(source, os.path.join(self._legacy_dir.name, filename))

        def setup_demo(self, server=None, extra_cmdline_args=None, bootstrap_server=False):
            extra_args = ['--persistence-dir', self._new_persistence_dir,
                          '--legacy-dm-persistence-file',
                          os.path.join(self._legacy_dir.name, 'dm_persistence'),
                          '--legacy-attribute-storage-persistence-file',
                          os.path.join(self._legacy_dir.name, 'attr_storage_persistence')]
            if server is None:
                extra_args.append('--start-offline')
            self.setup_demo_with_servers(
                servers=[server] if server is not None else [],
                num_servers_passed=0, auto_register=False,
                bootstrap_server=bootstrap_server,
                endpoint_name='legacy_persistence',
                minimum_version='1.1', maximum_version='1.1',
                extra_cmdline_args=extra_args + (extra_cmdline_args or []))

        def remove_legacy_files(self):
            # Remove the legacy files so the restart must use the new format.
            self._legacy_dir.cleanup()

        def tearDown(self):
            super().tearDown(auto_deregister=self.AUTO_DEREGISTER)

        def assert_server_restored(self):
            self.assertDemoRegisters(version='1.1', lifetime=86400,
                                     endpoint='legacy_persistence',
                                     timeout_s=5)
            for rid, expected in ((RID.Server.ShortServerID, '1'),
                                  (RID.Server.Lifetime, '86400'),
                                  (RID.Server.Binding, 'U')):
                self.assertEqual(expected.encode(),
                                 self.read_resource(self.serv, OID.Server, 1, rid).content)

        def assert_attributes_restored(self):
            for path, attributes in self.ATTRIBUTES:
                links = self.discover_path(self.serv, path).content.decode().split(',')
                self.assertIn('<%s>;%s' % (path, ';'.join(attributes)), links)


class LegacyPersistenceNoSec(LegacyPersistence.Test):
    FIXTURE = 'nosec'

    def setUp(self):
        super().setUp()
        self.setup_demo(Lwm2mServer(coap.Server(listen_port=5683)))

    def runTest(self):
        _, restored = self.read_log_until_match(
            b'Restored legacy persistence files', timeout_s=5, alt_offset=0)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()

        self.request_demo_shutdown(deregister_servers=[self.serv], timeout_s=5)
        self._terminate_demo()
        self.assertTrue(self.read_persistence_snapshots(self._new_persistence_dir))
        self.remove_legacy_files()
        self.serv.reset()
        log_offset = os.path.getsize(self.demo_process.log_file_path)
        self._start_demo(self._last_start_demo_args)

        _, restored = self.read_log_until_match(
            b'Anjay state restored from persistence', timeout_s=5,
            alt_offset=log_offset)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()


class LegacyPersistencePsk(LegacyPersistence.Test):
    FIXTURE = 'psk'

    def setUp(self):
        super().setUp()
        self.setup_demo(Lwm2mServer(coap.DtlsServer(
            listen_port=5684, psk_identity=b'sesame', psk_key=b'password')))

    def runTest(self):
        _, restored = self.read_log_until_match(
            b'Restored legacy persistence files', timeout_s=5, alt_offset=0)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()

        self.request_demo_shutdown(deregister_servers=[self.serv], timeout_s=5)
        self._terminate_demo()
        self.assertTrue(self.read_persistence_snapshots(self._new_persistence_dir))
        self.remove_legacy_files()
        self.serv.reset()
        log_offset = os.path.getsize(self.demo_process.log_file_path)
        self._start_demo(self._last_start_demo_args)

        _, restored = self.read_log_until_match(
            b'Anjay state restored from persistence', timeout_s=5,
            alt_offset=log_offset)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()


class LegacyPersistenceCert(LegacyPersistence.Test):
    FIXTURE = 'cert'

    def setUp(self):
        super().setUp()
        self.setup_demo(Lwm2mServer(coap.DtlsServer(
            listen_port=5684, ca_file=self.cert_file('root.crt'),
            crt_file=self.cert_file('server.crt'), key_file=self.cert_file('server.key'))))

    def runTest(self):
        _, restored = self.read_log_until_match(
            b'Restored legacy persistence files', timeout_s=5, alt_offset=0)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()

        self.request_demo_shutdown(deregister_servers=[self.serv], timeout_s=5)
        self._terminate_demo()
        self.assertTrue(self.read_persistence_snapshots(self._new_persistence_dir))
        self.remove_legacy_files()
        self.serv.reset()
        log_offset = os.path.getsize(self.demo_process.log_file_path)
        self._start_demo(self._last_start_demo_args)

        _, restored = self.read_log_until_match(
            b'Anjay state restored from persistence', timeout_s=5,
            alt_offset=log_offset)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()




class LegacyPersistenceAccessControl(LegacyPersistence.Test):
    FIXTURE = 'access_control'

    def setUp(self):
        super().setUp()
        self.setup_demo(Lwm2mServer(coap.Server(listen_port=5683)))

    def assert_access_control_restored(self):
        response = self.read_object(self.serv, OID.AccessControl,
                                    accept=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        entries = [instance.value for instance in TLV.parse(response.content)]
        for oid, iid, mask in ((OID.Device, 0, 1), (OID.Server, 1, 7)):
            expected = [TLV.make_resource(RID.AccessControl.TargetOID, oid),
                        TLV.make_resource(RID.AccessControl.TargetIID, iid),
                        TLV.make_multires(RID.AccessControl.ACL, [(1, mask)]),
                        TLV.make_resource(RID.AccessControl.Owner, 65535)]
            self.assertEqual(1, entries.count(expected))

    def runTest(self):
        _, restored = self.read_log_until_match(
            b'Restored legacy persistence files', timeout_s=5, alt_offset=0)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()
        self.assert_access_control_restored()

        self.request_demo_shutdown(deregister_servers=[self.serv], timeout_s=5)
        self._terminate_demo()
        self.assertTrue(self.read_persistence_snapshots(self._new_persistence_dir))
        self.remove_legacy_files()
        self.serv.reset()
        log_offset = os.path.getsize(self.demo_process.log_file_path)
        self._start_demo(self._last_start_demo_args)

        _, restored = self.read_log_until_match(
            b'Anjay state restored from persistence', timeout_s=5,
            alt_offset=log_offset)
        self.assertIsNotNone(restored)
        self.assert_server_restored()
        self.assert_attributes_restored()
        self.assert_access_control_restored()

