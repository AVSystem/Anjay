# -*- coding: utf-8 -*-
#
# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

import enum
import inspect
import io
import logging
import os
import re
import shutil
import subprocess
import tempfile
import threading
import unittest
from typing import TypeVar

from framework_tools.lwm2m import coap
from framework_tools.lwm2m.coap.transport import Transport
from framework_tools.lwm2m.tlv import TLV
from framework_tools.lwm2m.messages import *
from framework_tools.lwm2m.server import Lwm2mServer
from .asserts import Lwm2mAsserts
from .test_utils import *
from .lwm2m_test import *

try:
    import dpkt

    _DPKT_AVAILABLE = True
except ImportError:
    _DPKT_AVAILABLE = False

T = TypeVar('T')


class LogType(enum.Enum):
    Console = 'console'
    Valgrind = 'valgrind'
    Pcap = 'pcap'

    def extension(self):
        if self == LogType.Pcap:
            return '.pcapng'
        else:
            return '.log'


def read_some_with_timeout(fd, timeout_s):
    import select
    deadline = time.time() + timeout_s
    while True:
        if timeout_s < 0:
            return b''
        r, w, x = select.select([fd], [], [fd], timeout_s)
        if len(r) > 0 or len(x) > 0:
            buf = fd.read(65536)
            if buf is not None and len(buf) > 0:
                return buf
        timeout_s = deadline - time.time()


def ensure_dir(dir_path):
    try:
        os.makedirs(dir_path)
    except OSError:
        if not os.path.isdir(dir_path):
            raise


class CleanupList(list):
    def __call__(self):
        def merge_exceptions(old, new):
            """
            Adds the "old" exception as a context of the "new" one and returns
            the "new" one.

            If the "new" exception already has a context, the "old" one is added
            at the end of the chain, as the context of the innermost exception
            that does not have a context.

            When the returned exception is rethrown, it will be logged by the
            standard Python exception formatter as something like:

                Exception: old exception

                During handling of the above exception, another exception occurred:

                Traceback (most recent call last):
                  ...
                Exception: new exception

            :param old: "old" exception
            :param new: "new" exception
            :return: "new" exception with updated context information
            """
            tmp = new
            while tmp.__context__ is not None:
                if tmp.__context__ is old:
                    return new
                tmp = tmp.__context__
            tmp.__context__ = old
            return new

        exc = None
        for cleanup_func in self:
            try:
                cleanup_func()
            except Exception as e:
                exc = merge_exceptions(exc, e)

        if exc is not None:
            raise exc

    def __enter__(self):
        return self

    def __exit__(self, _type, value, _traceback):
        return self()


class Lwm2mDmOperations(Lwm2mAsserts):
    def _perform_action(self, server, request, expected_response, timeout_s=None, deadline=None):
        server.send(request)
        if timeout_s is None and deadline is None:
            timeout_s = -1

        if server.transport == Transport.UDP and request.msg_id is not None and request.msg_id is not ANY:
            filter = lambda pkt: pkt.msg_id == request.msg_id
        elif expected_response.token is not ANY:
            filter = lambda pkt: pkt.token == expected_response.token
        else:
            filter = lambda pkt: isinstance(pkt, type(expected_response))

        res = server.recv(timeout_s=timeout_s, deadline=deadline, filter=filter)
        self.assertMsgEqual(expected_response, res)
        return res

    def _make_expected_res(self, req, success_res_cls, expect_error_code):
        req.fill_placeholders()

        if expect_error_code is None:
            return success_res_cls.matching(req)()
        else:
            return Lwm2mErrorResponse.matching(req)(code=expect_error_code)

    def create_instance_with_arbitrary_payload(self, server, oid,
                                               format=coap.ContentFormat.APPLICATION_LWM2M_TLV,
                                               iid=None, payload=b'', expect_error_code=None,
                                               **kwargs):
        if iid is None:
            raise ValueError("IID cannot be None")

        req = Lwm2mCreate(path='/%d' % oid, content=payload, format=format)
        expected_res = self._make_expected_res(
            req, Lwm2mCreated, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def create_instance_with_payload(self, server, oid, iid=None, payload=b'',
                                     expect_error_code=None, **kwargs):
        if iid is None:
            raise ValueError("IID cannot be None")

        instance_tlv = TLV.make_instance(
            instance_id=iid, content=payload).serialize()
        return self.create_instance_with_arbitrary_payload(server=server, oid=oid, iid=iid,
                                                           payload=instance_tlv,
                                                           expect_error_code=expect_error_code,
                                                           **kwargs)

    def create_instance(self, server, oid, iid=None, expect_error_code=None, **kwargs):
        instance_tlv = None if iid is None else TLV.make_instance(
            instance_id=iid).serialize()
        req = Lwm2mCreate('/%d' % oid, instance_tlv)
        expected_res = self._make_expected_res(
            req, Lwm2mCreated, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def create_instance_path(self, server, path, iid=None, expect_error_code=None, **kwargs):
        instance_tlv = None if iid is None else TLV.make_instance(
            instance_id=iid).serialize()
        req = Lwm2mCreate(path, instance_tlv)
        expected_res = self._make_expected_res(
            req, Lwm2mCreated, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def create(self, server, path, expect_error_code=None, **kwargs):
        req = Lwm2mCreate(Lwm2mPath(path), None)
        expected_res = self._make_expected_res(
            req, Lwm2mCreated, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def delete_instance(self, server, oid, iid, expect_error_code=None, **kwargs):
        req = Lwm2mDelete('/%d/%d' % (oid, iid))
        expected_res = self._make_expected_res(
            req, Lwm2mDeleted, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def delete(self, server, path, expect_error_code=None, **kwargs):
        req = Lwm2mDelete(Lwm2mPath(path))
        expected_res = self._make_expected_res(
            req, Lwm2mDeleted, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def read_path(self, server, path, expect_error_code=None, accept=None, **kwargs):
        req = Lwm2mRead(path, accept=accept)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def read_resource_instance(self, server, oid, iid, rid, riid, expect_error_code=None,
                               accept=None, **kwargs):
        return self.read_path(server, '/%d/%d/%d/%d' % (oid, iid, rid, riid), expect_error_code,
                              accept=accept, **kwargs)

    def read_resource(self, server, oid, iid, rid, expect_error_code=None, accept=None, **kwargs):
        return self.read_path(server, '/%d/%d/%d' % (oid, iid, rid), expect_error_code,
                              accept=accept, **kwargs)

    def read_instance(self, server, oid, iid, expect_error_code=None, accept=None, **kwargs):
        return self.read_path(server, '/%d/%d' % (oid, iid), expect_error_code,
                              accept=accept, **kwargs)

    def read_object(self, server, oid, expect_error_code=None, accept=None, **kwargs):
        return self.read_path(server, '/%d' % oid, expect_error_code, accept=accept, **kwargs)

    def read_composite(self, server, paths=[], expect_error_code=None, accept=None, **kwargs):
        req = Lwm2mReadComposite(paths=paths, accept=accept)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def observe_composite(self, server, paths=[], expect_error_code=None, accept=None, **kwargs):
        req = Lwm2mObserveComposite(paths=paths, accept=accept)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def write_composite(self, server, content=b'', expect_error_code=None,
                        format=coap.ContentFormat.APPLICATION_LWM2M_SENML_CBOR,
                        **kwargs):
        req = Lwm2mWriteComposite(content=content, format=format)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def write_object(self, server, oid, content=b'', expect_error_code=None,
                     format=coap.ContentFormat.APPLICATION_LWM2M_TLV, **kwargs):
        req = Lwm2mWrite('/%d' % (oid,), content, format=format)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def write_instance(self, server, oid, iid, content=b'', partial=False, expect_error_code=None,
                       format=coap.ContentFormat.APPLICATION_LWM2M_TLV, **kwargs):
        req = Lwm2mWrite('/%d/%d' % (oid, iid), content,
                         format=format,
                         update=partial)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def write_resource(self, server, oid, iid, rid, content=b'', partial=False,
                       format=coap.ContentFormat.TEXT_PLAIN,
                       expect_error_code=None, **kwargs):
        req = Lwm2mWrite('/%d/%d/%d' % (oid, iid, rid), content, format=format,
                         update=partial)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def write_resource_instance(self, server, oid, iid, rid, riid, content=b'', partial=False,
                                format=coap.ContentFormat.TEXT_PLAIN,
                                expect_error_code=None, **kwargs):
        req = Lwm2mWrite('/%d/%d/%d/%d' % (oid, iid, rid, riid), content, format=format,
                         update=partial)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def write_path(self, server, path, content=b'', partial=False,
                                format=coap.ContentFormat.TEXT_PLAIN,
                                expect_error_code=None, **kwargs):
        req = Lwm2mWrite(path, content, format=format,
                         update=partial)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def execute_resource(self, server, oid, iid, rid, content=b'', expect_error_code=None,
                         **kwargs):
        req = Lwm2mExecute('/%d/%d/%d' % (oid, iid, rid), content=content)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)
    
    def execute_resource_path(self, server, path, content=b'', expect_error_code=None,
                         **kwargs):
        req = Lwm2mExecute(path, content=content)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    @staticmethod
    def make_path(*args):
        def ensure_valid_path(args):
            import itertools
            valid_args = list(itertools.takewhile(
                lambda x: x is not None, list(args)))
            if not all(x is None for x in args[len(valid_args):]):
                raise AttributeError
            return valid_args

        return '/' + '/'.join(map(lambda arg: '%d' % arg, ensure_valid_path(list(args))))

    def discover(self, server, oid=None, iid=None, rid=None, depth=None, expect_error_code=None,
                 **kwargs):
        req = Lwm2mDiscover(self.make_path(oid, iid, rid), depth)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)
    
    def discover_path(self, server, path=None, depth=None, expect_error_code=None,
                 **kwargs):
        req = Lwm2mDiscover(path, depth)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)

    def observe(self, server, oid=None, iid=None, rid=None, riid=None, expect_error_code=None,
                **kwargs):
        req = Lwm2mObserve(
            Lwm2mDmOperations.make_path(oid, iid, rid, riid), **kwargs)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res)

    def observe_path(self, server, path, expect_error_code=None,
                **kwargs):
        req = Lwm2mObserve(path, **kwargs)
        expected_res = self._make_expected_res(
            req, Lwm2mContent, expect_error_code)
        return self._perform_action(server, req, expected_res)

    def write_attributes(self, server, oid=None, iid=None, rid=None, query=[],
                         expect_error_code=None, **kwargs):
        req = Lwm2mWriteAttributes(
            Lwm2mDmOperations.make_path(oid, iid, rid), query=query)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)
    
    def write_attributes_path(self, server, path=None, query=[],
                         expect_error_code=None, **kwargs):
        req = Lwm2mWriteAttributes(path, query=query)
        expected_res = self._make_expected_res(
            req, Lwm2mChanged, expect_error_code)
        return self._perform_action(server, req, expected_res, **kwargs)


class Lwm2mTest(unittest.TestCase, Lwm2mAsserts):
    DEFAULT_MSG_TIMEOUT = 9000.0
    DEFAULT_COMM_TIMEOUT = 9000.0

    def __init__(self, test_method_name):
        super().__init__(test_method_name)

        self.servers = []
        self.bootstrap_server = None

    def setUp(self, extra_cmdline_args=None, psk_identity=None, psk_key=None, client_ca_path=None,
              client_ca_file=None, server_crt_file=None, server_key_file=None,
              transport=Transport.UDP, *args, **kwargs):
        assert ((psk_identity is None) == (psk_key is None))
        extra_args = []
        tls_server_kwargs = {'transport': transport}
        if 'ciphersuites' in kwargs:
            tls_server_kwargs['ciphersuites'] = kwargs['ciphersuites']
        if psk_identity:
            extra_args += ['--identity', str(binascii.hexlify(psk_identity), 'ascii'),
                           '--key', str(binascii.hexlify(psk_key), 'ascii')]
            coap_server_builder = lambda: coap.TlsServer(psk_identity=psk_identity, psk_key=psk_key,
                                                         **tls_server_kwargs)
        elif server_crt_file:
            coap_server_builder = lambda: coap.TlsServer(ca_path=client_ca_path,
                                                         ca_file=client_ca_file,
                                                         crt_file=server_crt_file,
                                                         key_file=server_key_file,
                                                         **tls_server_kwargs)
        else:
            coap_server_builder = lambda: coap.Server(transport=transport)
        if extra_cmdline_args is not None:
            extra_args += extra_cmdline_args

        if 'servers' not in kwargs:
            kwargs['servers'] = [Lwm2mServer(coap_server_builder())]
        elif isinstance(kwargs['servers'], int):
            servers = []
            for i in range(kwargs['servers']):
                servers.append(Lwm2mServer(coap_server_builder()))
            kwargs['servers'] = servers

        if kwargs.get('bootstrap_server', None) is True:
            kwargs['bootstrap_server'] = Lwm2mServer(coap_server_builder())

        self.setup_demo_with_servers(extra_cmdline_args=extra_args, *args, **kwargs)

    @unittest.skip
    def runTest(self):
        raise NotImplementedError('runTest not implemented')

    def tearDown(self, *args, **kwargs):
        self.teardown_demo_with_servers(*args, **kwargs)

    def make_persistence_dir(self):
        storage = tempfile.TemporaryDirectory()
        self.addCleanup(storage.cleanup)
        return storage.name

    def read_persistence_snapshots(self, directory):
        snapshots = {}
        for filename in ('state-a', 'state-b'):
            path = os.path.join(directory, filename)
            try:
                with open(path, 'rb') as snapshot:
                    snapshots[path] = snapshot.read()
            except FileNotFoundError:
                pass
        return snapshots

    def set_config(self, config):
        self.config = config

    def log_filename(self, extension='.log'):
        return os.path.join(self.suite_name(), self.test_name() + extension)

    def test_name(self):
        return self.__class__.__name__

    def suite_name(self):
        test_root = self.config.suite_root_path or os.path.dirname(
            os.path.dirname(os.path.abspath(__file__)))
        name = os.path.abspath(inspect.getfile(type(self)))

        if name.endswith('.py'):
            name = name[:-len('.py')]
        name = name[len(test_root):] if name.startswith(test_root) else name
        name = name.lstrip('/')
        return name.replace('/', '.')

    def make_demo_args(self,
                       endpoint_name,
                       servers,
                       minimum_version,
                       maximum_version,
                       fw_updated_marker_path,
                       afu_marker_path=None,
                       afu_original_img_file_path=None,
                       sw_mgmt_persistence_file=None,
                       tls_version='TLSv1.2',
                       forced_client_security_mode=None,
                       ciphersuites=None):

        if forced_client_security_mode == None:
            security_modes = set(serv.security_mode() for serv in servers)

            self.assertLessEqual(len(security_modes), 1,
                                'Attempted to mix security modes')

            security_mode = next(iter(security_modes), 'nosec')
        else:
            security_mode = forced_client_security_mode

        if security_mode == 'nosec':
            protocol = 'coap'
        else:
            protocol = 'coaps'

        args = ['--endpoint-name', endpoint_name,
                '-v', minimum_version, '-V', maximum_version,
                '--security-mode', security_mode]
        if fw_updated_marker_path is not None:
            args += ['--fw-updated-marker-path', fw_updated_marker_path]
        if afu_marker_path is not None:
            args += ['--afu-marker-path', afu_marker_path]
        if afu_original_img_file_path is not None:
            args += ['--afu-original-img-file-path', afu_original_img_file_path]
        if sw_mgmt_persistence_file is not None:
            args += ['--sw-mgmt-persistence-file', sw_mgmt_persistence_file]
        if tls_version is not None:
            args += ['--tls-version', tls_version]
        if ciphersuites is not None:
            args += ['--ciphersuites', ','.join(map(hex, ciphersuites))]

        for serv in servers:
            if serv.transport == Transport.TCP:
                protocol += '+' + str(Transport.TCP)
            args += ['--server-uri', '%s://127.0.0.1:%d' %
                     (protocol, serv.get_listen_port(),)]

        return args

    def logs_path(self, log_type, log_root=None, **kwargs):
        assert type(log_type) == LogType

        dir_path = os.path.join(
            log_root or self.config.logs_path, log_type.value)
        log_path = os.path.join(dir_path, self.log_filename(
            **kwargs, extension=log_type.extension()))
        ensure_dir(os.path.dirname(log_path))
        return log_path

    def read_log_until_match(self, regex, timeout_s, alt_offset=None):
        orig_offset = self.demo_process.log_file.tell()

        if alt_offset is not None:
            self.demo_process.log_file.seek(alt_offset, io.SEEK_SET)

        deadline = time.time() + timeout_s
        out = bytearray()
        while True:
            # Retain only the last two lines - two, because the regexes sometimes check for the end-of-line
            last_lf = out.rfind(b'\n')
            if last_lf >= 0:
                second_to_last_lf = out.rfind(b'\n', 0, last_lf)
                if second_to_last_lf >= 0:
                    del out[0:second_to_last_lf + 1]

            if self.demo_process.poll() is not None:
                partial_timeout = 0
            else:
                partial_timeout = min(max(deadline - time.time(), 0.0), 1.0)

            out += read_some_with_timeout(self.demo_process.log_file, partial_timeout)

            match = re.search(regex, out)
            if match:
                # Move the file pointer to just after the match, in case we've read more
                move_offset = match.end() - len(out)

                if move_offset != 0:
                    assert move_offset < 0
                    self.demo_process.log_file.seek(move_offset, io.SEEK_CUR)

                if alt_offset is not None:
                    new_alt_offset = self.demo_process.log_file.tell()
                    self.demo_process.log_file.seek(orig_offset, io.SEEK_SET)
                    return new_alt_offset, match

                return match
            elif partial_timeout <= 0.0:
                self.demo_process.log_file.seek(orig_offset, io.SEEK_SET)
                return (alt_offset, None) if alt_offset is not None else None

    def _get_valgrind_args(self):
        import shlex

        valgrind_list = []
        if 'VALGRIND' in os.environ and os.environ['VALGRIND']:
            valgrind_list = shlex.split(os.environ['VALGRIND'])
            valgrind_list += ['--log-file=' + self.logs_path(LogType.Valgrind)]

        return valgrind_list

    def _get_demo_executable(self):
        demo_executable = os.path.join(
            self.config.demo_path, self.config.demo_cmd)

        def is_file_executable(file_path):
            return os.path.isfile(file_path) and os.access(file_path, os.X_OK)

        if not is_file_executable(demo_executable):
            print('ERROR: %s is NOT executable' % (demo_executable,), file=sys.stderr)
            sys.exit(-1)

        return demo_executable

    def _get_demo_config_log(self):
        import subprocess

        if not hasattr(self, '_demo_config_log'):
            self._demo_config_log = subprocess.run(
                [self._get_demo_executable(), '-e', 'dummy', '-u', 'invalid'],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT
            ).stdout.decode('utf-8', errors='replace')

        return self._demo_config_log


    def isFeatureEnabled(self, feature):
        output = self._get_demo_config_log()
        return f'{feature} = ON' in output

    def isTLS13Available(self):
        output = self._get_demo_config_log()
        return f'TLS 1.3 is available' in output

    def skipIfConnectionIDUnavailable(self):
        import unittest

        if f'Connection ID is unavailable' in self._get_demo_config_log():
            raise unittest.SkipTest("connection_id support is unavailable in Anjay's crypto backend")

    def skipIfTLS13Available(self):
        import unittest

        if f'TLS 1.3 is available' in self._get_demo_config_log():
            raise unittest.SkipTest("TLS 1.3 encrypts its handshake messages")

    def skipIfFeatureStatus(self, log, message):
        import unittest

        if log in self._get_demo_config_log():
            raise unittest.SkipTest(message)

    def _start_demo(self, cmdline_args, timeout_s=60, prepend_args=None):
        """
        Starts the demo executable with given CMDLINE_ARGS.
        """
        demo_executable = self._get_demo_executable()
        if (os.environ.get('RR')
                or ('RRR' in os.environ
                    and test_or_suite_matches_query_regex(self, os.environ['RRR']))):
            logging.info('*** rr-recording enabled ***')
            # ignore valgrind if rr was requested
            args_prefix = ['rr', 'record']
        else:
            args_prefix = self._get_valgrind_args()

        demo_args = (prepend_args or []) + args_prefix + [demo_executable] + cmdline_args

        import shlex
        console_log_path = self.logs_path(LogType.Console)
        console = open(console_log_path, 'ab')
        console.write((' '.join(map(shlex.quote, demo_args)) + '\n\n').encode('utf-8'))
        console.flush()

        log_file_pos = console.tell()

        logging.debug('starting demo: %s', ' '.join(
            '"%s"' % arg for arg in demo_args))
        import subprocess
        self.demo_process = subprocess.Popen(demo_args,
                                             stdin=subprocess.PIPE,
                                             stdout=console,
                                             stderr=console,
                                             bufsize=0)
        self.demo_process.log_file_write = console
        self.demo_process.log_file_path = console_log_path
        self.demo_process.log_file = open(
            console_log_path, mode='rb', buffering=0)
        self.demo_process.log_file.seek(log_file_pos)

        if timeout_s is not None:
            # wait until demo process starts
            if self.read_log_until_match(regex=re.escape(b'*** ANJAY DEMO STARTUP FINISHED ***'),
                                         timeout_s=timeout_s) is None:
                raise self.failureException(
                    'demo executable did not start in time')

    DUMPCAP_COMMAND = 'dumpcap'

    @staticmethod
    def dumpcap_available():
        return not os.getenv('NO_DUMPCAP') and shutil.which(Lwm2mTest.DUMPCAP_COMMAND) is not None

    def _start_dumpcap(self, servers):
        self.dumpcap_process = None
        if not self.dumpcap_available():
            return

        def _filter_expr(servers):
            """
            Generates a pcap_compile()-compatible filter program so that dumpcap will only capture packets that are
            actually relevant to the current tests.

            Captured packets will include (depending on protocol):
            - UDP: datagrams sent or received on any of the given server ports, plus related ICMP Port Unreachable messages
            - TCP: segments sent or received on any of the given server ports
            """

            packet_filter=[]
            for server in servers:
                transport = server.get_transport()
                port = server.get_listen_port()

                if transport == Transport.UDP:
                    # Filter expression for "source or destination UDP port is any of ports"
                    udp_filter = f'(udp port {port})'

                    # Below is the generation of filter expression for the ICMP messages.
                    # Note that icmp[N] syntax accesses the Nth byte since the beginning of ICMP header
                    # and icmp[N:M] syntax accesses an M-byte value starting at icmp[N]
                    # - icmp[0] - ICMP type; 3 ~ Destination Unreachable
                    # - icmp[1] - ICMP code; for Destination Unreachable: 3 ~ Destination port unreachable
                    # - icmp[8] is the first byte of the IP header of a copy of the packet that caused the error
                    #   - icmp[17] is the IP protocol number; 17 ~ UDP
                    #   - IPv4 header is normally 20 bytes long (we don't anticipate options), so UDP header starts at icmp[28]
                    #   - icmp[28:2] is the source UDP port of the original packet
                    #   - icmp[30:2] is the destination UDP port of the original packet
                    icmp_pu_filter = ('(icmp[28:2] = 0x%04x) or (icmp[30:2] = 0x%04x)' % (port, port))
                    packet_filter.append(f'({udp_filter} or ((icmp[0] = 3) and (icmp[1] = 3) and (icmp[17] = 17) and ({icmp_pu_filter})))')
                
                elif transport == Transport.TCP:
                    # Filter expression for "source or destination TCP port is any of ports"
                    packet_filter.append(f'(tcp port {port})')
                else:
                    raise ValueError(f"Unknown transport: {transport}")

            return ' or '.join(packet_filter)

        self.dumpcap_file_path = self.logs_path(LogType.Pcap)
        dumpcap_command = [self.DUMPCAP_COMMAND, '-w',
                           self.dumpcap_file_path, '-i', 'lo', '-f', _filter_expr(servers)]
        self.dumpcap_process = subprocess.Popen(dumpcap_command,
                                                stdin=subprocess.DEVNULL,
                                                stdout=subprocess.DEVNULL,
                                                stderr=subprocess.PIPE,
                                                bufsize=0)

        # It takes a little while (around 0.5-0.6 seconds on a normal PC) for dumpcap to initialize and actually start
        # capturing packets. We want all relevant packets captured, so we need to wait until dumpcap reports it's ready.
        # Also, if we haven't done this, there would be a possibility that _terminate_dumpcap() would be called before
        # full initialization of dumpcap - it would then essentially ignore the SIGTERM and our test would hang waiting
        # for dumpcap's termination that would never come.
        dumpcap_stderr = bytearray(b'')
        MAX_DUMCAP_STARTUP_WAIT_S = 30
        deadline = time.time() + MAX_DUMCAP_STARTUP_WAIT_S
        while time.time() < deadline:
            dumpcap_stderr += read_some_with_timeout(
                self.dumpcap_process.stderr, 1)
            if b'File:' in dumpcap_stderr:
                break
            if self.dumpcap_process.poll() is not None:
                raise ChildProcessError(
                    'Could not start %r\n' % (dumpcap_command,))
        else:
            raise ChildProcessError(
                'Could not start %r\n' % (dumpcap_command,))

        def _reader_func():
            try:
                while True:
                    data = self.dumpcap_process.stderr.read()
                    if len(data) == 0:  # EOF
                        break
            except:
                pass

        self.dumpcap_stderr_reader_thread = threading.Thread(
            target=_reader_func)
        self.dumpcap_stderr_reader_thread.start()

    def setup_demo_with_servers(self,
                                servers=1,
                                num_servers_passed=None,
                                bootstrap_server=False,
                                legacy_server_initiated_bootstrap_allowed=True,
                                extra_cmdline_args=[],
                                auto_register=True,
                                minimum_version='1.0',
                                maximum_version='1.0',
                                endpoint_name=DEMO_ENDPOINT_NAME,
                                lifetime=None,
                                binding=None,
                                lwm2m11_queue_mode=False,
                                fw_updated_marker_path=None,
                                **kwargs):
        """
        Starts the demo process and creates any required auxiliary objects (such as Lwm2mServer objects) or processes.

        :param servers:
        Lwm2mServer objects that shall be accessible to the test - they will be accessible through the self.servers
        list. May be either an iterable of Lwm2mServer objects, or an integer - in the latter case, an appropriate
        number of Lwm2mServer objects will be created.

        :param num_servers_passed:
        If passed, it shall be an integer that controls how many of the servers configured through the servers argument,
        will be passed to demo's command line. All of them are passed by default. This option may be useful if some
        servers are meant to be later configured e.g. via the Bootstrap Interface.

        :param bootstrap_server:
        Boolean value that controls whether to create a Bootstrap Server Lwm2mServer object. If true, it will be stored
        in self.bootstrap_server. The bootstrap server is not included in anything related to the servers and
        num_servers_passed arguments.

        :param extra_cmdline_args:
        List of command line arguments to pass to the demo process in addition to the ones generated from other
        arguments.

        :param auto_register:
        If true (default), self.assertDemoRegisters() will be called for each server provisioned via the command line.

        :param version:
        Passed down to self.assertDemoRegisters() if auto_register is true

        :param lifetime:
        Passed down to self.assertDemoRegisters() if auto_register is true

        :param binding:
        Passed down to self.assertDemoRegisters() if auto_register is true

        :return: None
        """
        demo_args = []

        if isinstance(servers, int):
            self.servers = [Lwm2mServer() for _ in range(servers)]
        else:
            self.servers = list(servers)

        servers_passed = self.servers
        if num_servers_passed is not None:
            servers_passed = servers_passed[:num_servers_passed]

        if bootstrap_server is True:
            self.bootstrap_server = Lwm2mServer()
        elif bootstrap_server:
            self.bootstrap_server = bootstrap_server
        else:
            self.bootstrap_server = None

        if self.bootstrap_server is not None:
            demo_args += [
                '--bootstrap' if legacy_server_initiated_bootstrap_allowed else '--bootstrap=client-initiated-only']
            all_servers = [self.bootstrap_server] + self.servers
            all_servers_passed = [self.bootstrap_server] + servers_passed
        else:
            all_servers = self.servers
            all_servers_passed = servers_passed

        if fw_updated_marker_path is None:
            fw_updated_marker_path = generate_temp_filename(
                dir='/tmp', prefix='anjay-fw-updated-')

        demo_args += self.make_demo_args(
            endpoint_name, all_servers_passed,
            minimum_version, maximum_version,
            fw_updated_marker_path, **kwargs)
        demo_args += extra_cmdline_args
        if lifetime is not None:
            demo_args += ['--lifetime', str(lifetime)]

        try:
            self.demo_process = None
            self._start_dumpcap(all_servers)
            self._start_demo(demo_args)

            if auto_register:
                if self.bootstrap_server is not None and (
                        len(servers_passed) == 0 or legacy_server_initiated_bootstrap_allowed):
                    # Bootstrap Server had to be passed first on the command line,
                    # but Anjay will connect to it last
                    all_servers_passed = servers_passed + [self.bootstrap_server]
                else:
                    all_servers_passed = servers_passed

                for serv in all_servers_passed:
                    if serv.security_mode() != 'nosec':
                        serv.listen()
                    if serv.transport == Transport.TCP:
                        self.assertTcpCsm(serv)
                for serv in servers_passed:
                    self.assertDemoRegisters(serv,
                                             version=maximum_version,
                                             lifetime=lifetime,
                                             binding=binding,
                                             lwm2m11_queue_mode=lwm2m11_queue_mode)
        except Exception:
            try:
                self.teardown_demo_with_servers(auto_deregister=False)
            finally:
                raise

    def teardown_demo_with_servers(self,
                                   auto_deregister=True,
                                   shutdown_timeout_s=5.0,
                                   force_kill=False,
                                   *args,
                                   **kwargs):
        """
        Shuts down the demo process, either by:
        - closing its standard input ("Ctrl+D" on its command line)
        - sending SIGTERM to it
        - sending SIGKILL to it
        Each of the above methods is tried one after another.

        :param auto_deregister:
        If true (default), self.assertDemoDeregisters() is called before shutting down for each server in the
        self.servers list (unless overridden by the deregister_servers argument).

        :param shutdown_timeout_s:
        Number of seconds to wait after each attempted method of shutting down the demo process before moving to the
        next one (close input -> SIGTERM -> SIGKILL).

        :param force_kill:
        If set to True, demo will be forcefully terminated, and its exit code will be ignored.

        :param deregister_servers:
        If auto_deregister is true, specifies the list of servers to call self.assertDemoDeregisters() on, overriding
        the default self.servers.

        :param args:
        Any other positional arguments to this function are passed down to self.assertDemoDeregisters().

        :param kwargs:
        Any other keyword arguments to this function are passed down to self.assertDemoDeregisters().

        :return: None
        """
        if auto_deregister and not 'deregister_servers' in kwargs:
            kwargs = kwargs.copy()
            kwargs['deregister_servers'] = self.servers

        with CleanupList() as cleanup_funcs:
            if not force_kill:
                cleanup_funcs.append(
                    lambda: self.request_demo_shutdown(*args, **kwargs))

            cleanup_funcs.append(lambda: self._terminate_demo(
                timeout_s=shutdown_timeout_s, force_kill=force_kill))
            for serv in self.servers:
                cleanup_funcs.append(serv.close)

            if self.bootstrap_server:
                cleanup_funcs.append(self.bootstrap_server.close)

            cleanup_funcs.append(self._terminate_dumpcap)

    def seek_demo_log_to_end(self):
        self.demo_process.log_file.seek(
            os.fstat(self.demo_process.log_file.fileno()).st_size)

    def communicate(self, cmd, timeout=-1, match_regex=re.escape('(DEMO)>')):
        """
        Writes CMD to the demo process stdin. If MATCH_REGEX is not None,
        blocks until given regex is found on demo process stdout.
        """
        if timeout < 0:
            timeout = self.DEFAULT_COMM_TIMEOUT

        self.seek_demo_log_to_end()
        # For some reason, writing to a closed pipe seems to behave a little
        # differently for macOS and Linux. On macOS, Python receives a SIGPIPE
        # and therefore throws a BrokenPipeError. Let's silence it.
        try:
            self.demo_process.stdin.write((cmd.strip('\n') + '\n').encode())
            self.demo_process.stdin.flush()
        except BrokenPipeError:
            pass

        if match_regex:
            result = self.read_log_until_match(match_regex.encode(), timeout_s=timeout)
            if result is not None:
                # we need to convert bytes-based match object to string-based one...
                return re.search(match_regex, result.group(0).decode(errors='replace'))

        return None

    def _terminate_demo_impl(self, demo, timeout_s, force_kill):
        if force_kill:
            demo.kill()
            demo.wait(timeout_s)
            return 0

        cleanup_actions = [
            (timeout_s, lambda _: None),  # check if the demo already stopped
            (timeout_s, lambda demo: demo.terminate()),
            (None, lambda demo: demo.kill())
        ]

        for timeout, action in cleanup_actions:
            action(demo)
            try:
                return demo.wait(timeout)
            except subprocess.TimeoutExpired:
                pass
            else:
                break
        return -1

    def _terminate_demo(self, timeout_s=5.0, force_kill=False):
        if self.demo_process is None:
            return

        exc = sys.exc_info()
        try:
            return_value = self._terminate_demo_impl(
                self.demo_process, timeout_s, force_kill)
            self.assertEqual(
                return_value, 0, 'demo terminated with nonzero exit code')
        except:
            if not exc[1]:
                raise
        finally:
            self.demo_process.log_file.close()
            self.demo_process.log_file_write.close()

    def _terminate_dumpcap(self):
        if self.dumpcap_process is None:
            logging.debug('dumpcap not started, skipping')
            return

        # wait until all packets are written
        last_size = -1
        size = -1

        MAX_DUMCAP_SHUTDOWN_WAIT_S = 30
        deadline = time.time() + MAX_DUMCAP_SHUTDOWN_WAIT_S
        while time.time() < deadline:
            if size != last_size:
                break
            time.sleep(0.1)
            last_size = size
            size = os.stat(self.dumpcap_file_path).st_size
        else:
            logging.warn(
                'dumpcap did not shut down on time, terminating anyway')

        self.dumpcap_process.terminate()
        self.dumpcap_process.wait()
        self.dumpcap_stderr_reader_thread.join()
        logging.debug('dumpcap terminated')

    def coap_ping(self, server=None, timeout_s=-1):
        serv = server or self.serv
        if serv.transport == Transport.TCP:
            req = coap.Packet(code=coap.Code.SIGNALING_PING)
            serv.send(req)
            self.assertEqual(coap.Code.SIGNALING_PONG, serv.recv(timeout_s=timeout_s).code)
            return
        req = Lwm2mEmpty(type=coap.Type.CONFIRMABLE)
        serv.send(req)
        self.assertMsgEqual(Lwm2mReset.matching(req)(), serv.recv(timeout_s=timeout_s))

    def request_demo_shutdown(self, deregister_servers=[], timeout_s=-1, *args, **kwargs):
        """
        Attempts to cleanly terminate demo by closing its STDIN.

        If DEREGISTER_SERVERS is a non-empty list, the function waits until
        demo deregisters from each server from the list.
        """
        for serv in deregister_servers:
            # send a CoAP ping to each of the connections
            # to make sure that all data has been processed by the client
            self.coap_ping(serv, timeout_s=timeout_s)

        logging.debug('requesting clean demo shutdown')
        if self.demo_process is None:
            logging.debug('demo not started, skipping')
            return

        self.demo_process.stdin.close()

        for serv in deregister_servers:
            self.assertDemoDeregisters(serv, reset=False, timeout_s=timeout_s, *args, **kwargs)

        logging.debug('demo terminated')

    def get_socket_count(self):
        return int(
            self.communicate('socket-count', match_regex='SOCKET_COUNT==([0-9]+)\n').group(1))

    def wait_until_socket_count(self, expected, timeout_s):
        deadline = time.time() + timeout_s
        while self.get_socket_count() != expected:
            if time.time() > deadline:
                raise TimeoutError('Desired socket count not reached')
            time.sleep(0.1)

    def get_non_lwm2m_socket_count(self):
        return int(self.communicate('non-lwm2m-socket-count',
                                    match_regex='NON_LWM2M_SOCKET_COUNT==([0-9]+)\n').group(1))

    def get_demo_port(self, server_index=None):
        if server_index is None:
            server_index = -1
        return int(
            self.communicate('get-port %s' % (server_index,), match_regex='PORT==([0-9]+)\n').group(
                1))

    def get_transport(self, socket_index=-1):
        return self.communicate('get-transport %s' % (socket_index,),
                                match_regex='TRANSPORT==([0-9a-zA-Z]+)\n').group(1)

    def get_all_connections_failed(self):
        return bool(int(self.communicate('get-all-connections-failed',
                                         match_regex='ALL_CONNECTIONS_FAILED==([0-9])\n').group(1)))

    def advance_demo_time(self, duration_s=0.0):
        self.communicate('advance-time %s' % duration_s)

    def ongoing_registration_exists(self):
        result = self.communicate('ongoing-registration-exists',
                                  match_regex='ONGOING_REGISTRATION==(true|false)\n').group(1)
        if result == "true":
            return True
        elif result == "false":
            return False
        raise ValueError("invalid value")


class SingleServerAccessor:
    @property
    def serv(self) -> Lwm2mServer:
        return self.servers[0]

    @serv.setter
    def serv(self, new_serv: Lwm2mServer):
        self.servers[0] = new_serv

    @serv.deleter
    def serv(self):
        del self.servers[0]


class Lwm2mSingleServerTest(Lwm2mTest, SingleServerAccessor):
    def runTest(self):
        pass


class Lwm2mDtlsSingleServerTest(Lwm2mSingleServerTest):
    PSK_IDENTITY = b'test-identity'
    PSK_KEY = b'test-key'

    def setUp(self, *args, **kwargs):
        assert (('psk_identity' in kwargs) == ('psk_key' in kwargs))
        if 'psk_identity' not in kwargs:
            kwargs['psk_identity'] = self.PSK_IDENTITY
            kwargs['psk_key'] = self.PSK_KEY
        super().setUp(*args, **kwargs)


class Lwm2mSingleTcpServerTest(Lwm2mSingleServerTest):
    def setUp(self, extra_cmdline_args=None, *args, **kwargs):
        extra_args = ['-q', 'T']
        if extra_cmdline_args is not None:
            extra_args += extra_cmdline_args

        super().setUp(extra_cmdline_args=extra_args, transport=Transport.TCP, *args, **kwargs)


class Lwm2mTlsSingleServerTest(Lwm2mSingleTcpServerTest):
    PSK_IDENTITY = b'test-identity'
    PSK_KEY = b'test-key'

    def setUp(self, *args, **kwargs):
        super().setUp(psk_identity=self.PSK_IDENTITY, psk_key=self.PSK_KEY, *args, **kwargs)


# This class **MUST** be specified as the first in superclass list, due to Python's method resolution order
# (see https://www.python-course.eu/python3_multiple_inheritance.php) and the fact that not all setUp() methods
# call super().setUp(). Failure to fulfill this requirement may lead to "make check" failing on systems
# without dpkt or dumpcap available.
class PcapEnabledTest(Lwm2mTest):
    def setUp(self, *args, **kwargs):
        if not (_DPKT_AVAILABLE and Lwm2mTest.dumpcap_available()):
            raise unittest.SkipTest('This test involves parsing PCAP file')
        return super().setUp(*args, **kwargs)

    def read_pcap(self):
        def decode_packet(data):
            # dumpcap captures contain Ethernet frames on Linux and
            # loopback ones on BSD
            for frame_type in [dpkt.ethernet.Ethernet, dpkt.loopback.Loopback]:
                pkt = frame_type(data)
                if isinstance(pkt.data, dpkt.ip.IP):
                    return pkt

            raise ValueError('Could not decode frame: %s' % pkt.hex())

        with open(self.dumpcap_file_path, 'rb') as f:
            r = dpkt.pcapng.Reader(f)
            for pkt in iter(r):
                yield decode_packet(pkt[1]).data

    def _wait_until_condition(self, timeout_s, step_s, condition: lambda pkts: True):
        if timeout_s is None:
            timeout_s = self.DEFAULT_MSG_TIMEOUT
        deadline = time.time() + timeout_s
        while True:
            if condition(self.read_pcap()):
                return
            if time.time() >= deadline:
                raise TimeoutError(
                    'Condition was not true in specified time interval')
            time.sleep(step_s)

    def _count_packets(self, condition: lambda pkts: True):
        result = 0
        for pkt in self.read_pcap():
            if condition(pkt):
                result += 1
        return result

    def _count_packets_stable(self, condition: lambda pkts: True,
                              timeout_s=None, poll_interval_s=0.1,
                              stable_for_s=0.5):
        if timeout_s is None:
            timeout_s = self.DEFAULT_MSG_TIMEOUT

        deadline = time.time() + timeout_s
        stable_deadline = None
        last_count = None
        last_exception = None

        while True:
            try:
                count = self._count_packets(condition)
                last_exception = None
            except (FileNotFoundError, ValueError, EOFError,
                    dpkt.dpkt.NeedData) as e:
                count = None
                last_exception = e

            now = time.time()
            if count is not None and count == last_count:
                if stable_deadline is None:
                    stable_deadline = now + stable_for_s
                elif now >= stable_deadline:
                    return count
            else:
                stable_deadline = None
                last_count = count

            if now >= deadline:
                if last_exception is not None:
                    raise TimeoutError(
                        'Packet count did not stabilize before timeout; '
                        'last parse error: %r' % (last_exception,))
                raise TimeoutError(
                    'Packet count did not stabilize before timeout; '
                    'last observed count: %r' % (last_count,))

            time.sleep(poll_interval_s)

    @staticmethod
    def is_icmp_unreachable(pkt):
        return isinstance(pkt, dpkt.ip.IP) \
            and isinstance(pkt.data, dpkt.icmp.ICMP) \
            and isinstance(pkt.data.data, dpkt.icmp.ICMP.Unreach)

    @staticmethod
    def is_dtls_handshake_packet(pkt):
        header = b'\x16'  # Content Type: Handshake
        header += b'\xfe\xfd'  # Version: DTLS 1.2
        header += b'\x00\x00'  # Epoch: 0
        if isinstance(pkt, dpkt.ip.IP) and isinstance(pkt.data, dpkt.udp.UDP):
            return pkt.udp.data[:len(header)] == header
        else:
            return False

    @staticmethod
    def is_nosec_register(pkt):
        try:
            # If it successfully parses as Lwm2mRegister it is a register
            Lwm2mRegister.from_packet(coap.Packet.parse(pkt.data.data))
            return True
        except:
            return False

    def count_nosec_register_packets(self):
        return self._count_packets(PcapEnabledTest.is_nosec_register)

    def count_icmp_unreachable_packets(self):
        return self._count_packets(PcapEnabledTest.is_icmp_unreachable)

    def count_dtls_handshake_packets(self):
        return self._count_packets(PcapEnabledTest.is_dtls_handshake_packet)

    def count_dtls_handshake_packets_stable(self, timeout_s=None,
                                            poll_interval_s=0.1,
                                            stable_for_s=0.5):
        return self._count_packets_stable(
            PcapEnabledTest.is_dtls_handshake_packet,
            timeout_s=timeout_s,
            poll_interval_s=poll_interval_s,
            stable_for_s=stable_for_s)

    def wait_until_icmp_unreachable_count(self, value, timeout_s=None, step_s=0.1):
        def count_of_icmps_is_expected(pkts):
            return self.count_icmp_unreachable_packets() >= value

        try:
            self._wait_until_condition(
                timeout_s=timeout_s, step_s=step_s, condition=count_of_icmps_is_expected)
        except TimeoutError:
            raise TimeoutError('ICMP Unreachable packet not generated')


def get_test_name(test):
    if isinstance(test, Lwm2mTest):
        return test.test_name()
    return test.id()


def get_full_test_name(test):
    if isinstance(test, Lwm2mTest):
        return test.suite_name() + '.' + test.test_name()
    return test.id()


def get_suite_name(suite):
    suite_names = []
    for test in suite:
        if isinstance(test, Lwm2mTest):
            suite_names.append(test.suite_name())
        elif isinstance(test, unittest.TestSuite):
            suite_names.append(get_suite_name(test))
        else:
            suite_names.append(test.id())

    suite_names = set(suite_names)
    assert len(suite_names) == 1

    return next(iter(suite_names)).replace('/', '.')


def test_or_suite_matches_query_regex(test_or_suite, query_regex):
    """
    Test or test suite matches regex query when at least one of following
    matches the regex:

    * test name,
    * suite name,
    * "suite_name.test_name" string.

    Substring matches are allowed unless the regex is anchored using ^ or $.
    """
    if isinstance(test_or_suite, unittest.TestCase):
        return (re.search(query_regex, get_test_name(test_or_suite))
                or re.search(query_regex, get_full_test_name(test_or_suite)))
    elif isinstance(test_or_suite, unittest.TestSuite):
        return re.search(query_regex, get_suite_name(test_or_suite))
    else:
        raise TypeError('Neither a test nor suite: %r' % test_or_suite)
