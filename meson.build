# SPDX-FileCopyrightText: 2021 Andrea Pappacoda
#
# SPDX-License-Identifier: MIT

project(
  'cpp-httplib',
  'cpp',
  license: 'MIT',
  default_options: [
    'cpp_std=c++11',
    'buildtype=release',
    'b_ndebug=if-release',
    'b_lto=true',
    'warning_level=3'
  ],
  meson_version: '>=0.63.0'
)

cxx = meson.get_compiler('cpp')

if cxx.sizeof('void *') != 8
  if host_machine.system() == 'windows'
    error('unsupported architecture: cpp-httplib doesn\'t support 32-bit Windows. Please use a 64-bit compiler.')
  else
    warning('cpp-httplib doesn\'t support 32-bit platforms. Please use a 64-bit compiler.')
  endif
endif

# Check just in case downstream decides to edit the source
# and add a project version
version = meson.project_version()
if version == 'undefined'
  version = cxx.get_define('CPPHTTPLIB_VERSION',
    prefix: '#include <httplib.h>',
    include_directories: include_directories('include')).strip('"')
  assert(version != '', 'failed to get version from httplib.h')
endif

deps = [dependency('threads')]
args = []

if get_option('tls').allowed()
  tls_found = false
  if get_option('tls_backend') == 'openssl'
    openssl_dep = dependency('openssl', version: '>=3.0.0', required: get_option('tls'))
    if openssl_dep.found()
      deps += openssl_dep
      args += '-DCPPHTTPLIB_OPENSSL_SUPPORT'
      tls_found = true
    endif
  else
    mbedtls_dep = dependency('mbedtls', required: get_option('tls'))
    mbedtlsx509_dep = dependency('mbedx509', required: get_option('tls'))
    mbedtlscrypto_dep = dependency('mbedcrypto', required: get_option('tls'))
    if mbedtls_dep.found() and mbedtlsx509_dep.found() and mbedtlscrypto_dep.found()
      deps += mbedtls_dep
      deps += mbedtlsx509_dep
      deps += mbedtlscrypto_dep
      args += '-DCPPHTTPLIB_MBEDTLS_SUPPORT'
      tls_found = true
    endif
  endif

  if tls_found and host_machine.system() == 'darwin'
    disable_macosx_certs = get_option('disable_macosx_automatic_root_certificates')
    if disable_macosx_certs
        args += '-DCPPHTTPLIB_DISABLE_MACOSX_AUTOMATIC_ROOT_CERTIFICATES'
    else
        macosx_keychain_dep = dependency('appleframeworks', modules: ['CFNetwork', 'CoreFoundation', 'Security'], required: true)
        deps += macosx_keychain_dep
    endif
  endif
endif

zlib_dep = dependency('zlib', required: get_option('zlib'))
if zlib_dep.found()
  deps += zlib_dep
  args += '-DCPPHTTPLIB_ZLIB_SUPPORT'
endif

brotli_deps = [dependency('libbrotlicommon', required: get_option('brotli'))]
brotli_deps += dependency('libbrotlidec',    required: get_option('brotli'))
brotli_deps += dependency('libbrotlienc',    required: get_option('brotli'))

brotli_found_all = true
foreach brotli_dep : brotli_deps
  if not brotli_dep.found()
    brotli_found_all = false
  endif
endforeach

if brotli_found_all
  deps += brotli_deps
  args += '-DCPPHTTPLIB_BROTLI_SUPPORT'
endif

zstd_dep = dependency('libzstd', required: get_option('zstd'))
if zstd_dep.found()
  deps += zstd_dep
  args += '-DCPPHTTPLIB_ZSTD_SUPPORT'
endif

async_ns_opt = get_option('non_blocking_getaddrinfo')

if host_machine.system() == 'windows'
  async_ns_dep = cxx.find_library('ws2_32', required: async_ns_opt)
elif host_machine.system() == 'darwin'
  async_ns_dep = dependency('appleframeworks', modules: ['CFNetwork', 'CoreFoundation'], required: async_ns_opt)
else
  async_ns_dep = cxx.find_library('anl', required: async_ns_opt)
endif

if async_ns_dep.found()
  deps += async_ns_dep
  args += '-DCPPHTTPLIB_USE_NON_BLOCKING_GETADDRINFO'
endif

cpp_httplib_dep = dependency('', required: false)

# Modular source tree (include/httplib/** + src/**.cc) is generated from the
# canonical httplib.h by scripts/carve.py and committed to the repo, so the
# compiled build just compiles the implementation units directly -- no
# configure-time codegen. scripts/amalgamate.py regenerates the single-header
# dist/httplib.h for vendoring; it is not needed here.
httplib_inc = include_directories('include')
httplib_sources = files(
  'src/httplib.cc',
  'src/core/result.cc',
  'src/client/stream_api.cc',
  'src/sse/sse.cc'
)

if get_option('compile')
  lib = library(
    'cpp-httplib',
    sources: httplib_sources,
    include_directories: httplib_inc,
    dependencies: deps,
    cpp_args: args,
    version: version,
    soversion: version.split('.')[0] + '.' + version.split('.')[1],
    install: true
  )
  install_subdir('include', install_dir: get_option('includedir'), strip_directory: true)
  cpp_httplib_dep = declare_dependency(
    compile_args: args,
    dependencies: deps,
    include_directories: httplib_inc,
    link_with: lib,
    version: version
  )

  import('pkgconfig').generate(
    lib,
    description: 'A C++ HTTP/HTTPS server and client library',
    extra_cflags: args,
    url: 'https://github.com/yhirose/cpp-httplib',
    version: version
  )
else
  install_subdir('include', install_dir: get_option('includedir'), strip_directory: true)
  cpp_httplib_dep = declare_dependency(compile_args: args, dependencies: deps, include_directories: httplib_inc, version: version)

  import('pkgconfig').generate(
    name: 'cpp-httplib',
    description: 'A C++ HTTP/HTTPS server and client library',
    install_dir: get_option('datadir')/'pkgconfig',
    url: 'https://github.com/yhirose/cpp-httplib',
    version: version
  )
endif

meson.override_dependency('cpp-httplib', cpp_httplib_dep)

if get_option('test')
  subdir('test')
endif
