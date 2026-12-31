// M6-3 asynchronous browse session.
//
// A QuirewiseBrowseSession owns one worker isolate with its own native
// QuirewiseImageRuntime context, a native executor worker pool and one output
// cache.  Every browse/view call (probe, open, info, frameInfo, thumbnail,
// estimate, submit, cancel, cache/accounting...) is executed in that worker
// isolate; the caller isolate only exchanges messages and receives
// TransferableTypedData pixel buffers.  The caller isolate never blocks on a
// native decode.
//
// Cancellation is a control message to the worker isolate's event loop, which
// stays responsive because it never calls a blocking native wait: it polls
// unfinished jobs with qwi_job_poll on a short timer and calls the native
// atomic qwi_job_cancel immediately.  A caller-side generation token makes the
// newest current request per view win regardless of message timing, on top of
// the native view generation check (job.stale).
import 'dart:async';
import 'dart:isolate';
import 'dart:typed_data';

import 'browse.dart';
import 'constants.dart';
import 'errors.dart';
import 'jobs.dart';
import 'owned.dart';
import 'runtime.dart';
import 'view.dart';

/// Configuration for a [QuirewiseBrowseSession].
///
/// These map to the native executor/cache options: [workers] →
/// `QwiExecutorOptions.worker_count` (native worker threads; 1..64; 1 by
/// default), [queueDepth] → `queue_depth` (1..4096; 32 by default), [prefetch]
/// → `prefetch_enabled` (OFF by default), [cacheBudget] → the output cache's
/// `max_bytes`, [maxLiveJobs] → `max_live_jobs`
/// (0 = inherit the context budget / worker+queue default).  The limits are
/// enforced by the native executor: exceeding a live-jobs/queue cap at submit
/// is [ImageFailure.tooLarge] / `budget.live_jobs`.
///
/// [cacheBudget] distinguishes "not specified" from an explicit zero:
///  * `null` (the default, `auto`): no explicit session cache is attached to
///    views; a reader-backed view then uses the native default internal cache
///    (bounded by the session total budget) so a default session gets hot
///    cache hits.  Use this (or a positive budget) for normal browsing.
///  * `0`: strictly zero retention.  An explicit zero-byte cache is attached
///    and views are created with `QWI_VIEW_OPTION_NO_DEFAULT_CACHE`; nothing is
///    cached and every render decodes.
///  * `> 0`: an explicit session output cache with that byte cap is attached
///    to every view (cache identity includes source id/rev, frame,
///    orientation, scale, viewport, tile and origin; bump the view revision
///    when a file is replaced).
///
/// Recommended browsing configuration for M7: explicit cache, for example
/// `cacheBudget: 32 << 20`, so cache statistics are observable.  The same
/// 32 MiB is counted inside the default 256 MiB / explicit 128 MiB total
/// session budget.
final class BrowseSessionOptions {
  const BrowseSessionOptions({
    this.workers = 1,
    this.queueDepth = 32,
    this.prefetch = false,
    this.cacheBudget,
    this.cacheMaxEntries = 0,
    this.cacheMaxEntryBytes = 0,
    this.maxLiveJobs = 0,
    this.closeTimeoutMs = 5000,
  });

  /// Native executor worker threads (1..64; 0 = native default 1).
  final int workers;

  /// Native queue depth for waiting jobs (1..4096; 0 = native default 32).
  final int queueDepth;

  /// Prefetch submissions allowed (OFF by default).
  final bool prefetch;

  /// Output cache byte cap: `null` = auto (no explicit cache; reader-backed
  /// views use the native default internal cache), `0` = explicitly disabled
  /// (zero retention), `> 0` = explicit cache byte cap.
  final int? cacheBudget;

  /// Output cache entry-count cap (0 = no count cap).
  final int cacheMaxEntries;

  /// Per-entry byte cap (0 = no separate cap).
  final int cacheMaxEntryBytes;

  /// Live jobs cap (0 = inherit); queued+running jobs count.
  final int maxLiveJobs;

  /// Default deadline for the drain inside [QuirewiseBrowseSession.close].
  final int closeTimeoutMs;

  Map<String, Object?> _toMap() => <String, Object?>{
    'workers': workers,
    'queueDepth': queueDepth,
    'prefetch': prefetch,
    'cacheBudget': cacheBudget,
    'cacheMaxEntries': cacheMaxEntries,
    'cacheMaxEntryBytes': cacheMaxEntryBytes,
    'maxLiveJobs': maxLiveJobs,
    'closeTimeoutMs': closeTimeoutMs,
  };

  @override
  String toString() =>
      'BrowseSessionOptions(workers: $workers, queueDepth: $queueDepth, '
      'prefetch: $prefetch, cacheBudget: $cacheBudget, maxLiveJobs: $maxLiveJobs)';
}

/// Asynchronous browse session: a worker isolate owns its own native context,
/// executor and output cache; the caller isolate only sends messages.
///
/// All pixel outputs delivered to the caller are Dart-owned `Uint8List`
/// copies transferred from the worker with `TransferableTypedData`; the
/// session counts those copies separately from the native accounting
/// ([dartCopyBytes], [dartCopyCount], [dartInputBytes]).
///
/// Newest-win rules: each [BrowseView] has a main-side current-request
/// sequence assigned synchronously by [BrowseView.submit] (and by
/// [BrowseView.render]) on top of the native view generation.  A result whose
/// submit was superseded by a later current submit on the same view is never
/// delivered: the job's `result` future completes with [ImageFailure.stale] /
/// `job.stale` (or `job.cancelled` when it was cancelled).  Prefetch jobs do
/// not supersede current work; they become stale as soon as a later current
/// request is submitted on the same view, and are cancelled eagerly by the
/// native executor when queued.
final class QuirewiseBrowseSession {
  QuirewiseBrowseSession._(
    this._send,
    this._receive,
    this._isolate,
    this._errorPort,
    this._exitPort,
    this.options, {
    required this.libraryPath,
    required this.librarySha256,
    required this.abiVersion,
    required this.versionString,
    required List<String> capabilities,
  }) : capabilities = List<String>.unmodifiable(capabilities);

  final SendPort _send;
  final ReceivePort _receive;
  final Isolate _isolate;
  final ReceivePort _errorPort;
  final ReceivePort _exitPort;
  final BrowseSessionOptions options;

  /// Absolute path of the native library loaded by the worker isolate.
  final String libraryPath;

  /// Lower-case hex SHA-256 reported by the worker's loaded library.
  final String librarySha256;

  /// Native ABI major (1).
  final int abiVersion;

  /// Native release version string reported by the worker's library.
  final String versionString;

  /// Static capability ids reported by the worker's library.
  final List<String> capabilities;

  final Map<int, Completer<Object?>> _pending = <int, Completer<Object?>>{};
  final Map<int, _MainJob> _jobs = <int, _MainJob>{};
  int _nextRequestId = 1;
  int _nextJobId = 1;
  int _dartCopyCount = 0;
  int _dartCopyBytes = 0;
  int _dartInputBytes = 0;

  bool _closed = false;
  bool _closing = false;
  bool _workerGone = false;
  Future<void>? _closeFuture;

  /// True once [close] has completed.
  bool get isClosed => _closed;

  /// Bytes of pixel outputs copied/transferred to this caller isolate
  /// (delivered [ImageViewResult] + [ImageThumbnail] rasters).  This is a
  /// Dart-side counter, separate from the native [ImageAccounting]; it is not
  /// included in any native category and is not process memory accounting.
  int get dartCopyBytes => _dartCopyBytes;

  /// Number of pixel outputs delivered to this caller isolate.
  int get dartCopyCount => _dartCopyCount;

  /// Bytes of encoded inputs transferred from the caller into the worker
  /// (probe/open calls).  Dart-side counter; separate from native accounting.
  int get dartInputBytes => _dartInputBytes;

  /// Number of currently outstanding jobs (submitted, result not yet
  /// delivered/cancelled) on the caller side.
  int get outstandingJobs => _jobs.length;

  static Future<QuirewiseBrowseSession> load({
    required String libraryPath,
    BrowseSessionOptions options = const BrowseSessionOptions(),
  }) async {
    if (options.closeTimeoutMs < 0) {
      throw ArgumentError.value(
        options.closeTimeoutMs,
        'closeTimeoutMs',
        'must be non-negative',
      );
    }
    if (options.cacheBudget != null && options.cacheBudget! < 0) {
      throw ArgumentError.value(
        options.cacheBudget,
        'cacheBudget',
        'must be non-negative (null selects auto, 0 disables retention)',
      );
    }
    final ReceivePort receive = ReceivePort();
    final ReceivePort errorPort = ReceivePort();
    final ReceivePort exitPort = ReceivePort();
    final Map<String, Object?> args = <String, Object?>{
      'send': receive.sendPort,
      'libraryPath': libraryPath,
      'options': options._toMap(),
    };
    final Isolate isolate = await Isolate.spawn(
      _browseWorkerEntry,
      args,
      onError: errorPort.sendPort,
      onExit: exitPort.sendPort,
      debugName: 'quirewise-browse-session',
    );
    final Completer<Map<String, Object?>> ready =
        Completer<Map<String, Object?>>();
    QuirewiseBrowseSession? created;
    late QuirewiseBrowseSession session;
    receive.listen((dynamic message) {
      if (!ready.isCompleted) {
        ready.complete(message as Map<String, Object?>);
      } else {
        session._onMessage(message);
      }
    });
    errorPort.listen((dynamic message) {
      if (!ready.isCompleted) {
        ready.completeError(
          ImageSdkError(
            code: ImageFailure.internal,
            operation: 'session.load',
            message:
                'the browse worker isolate failed before it was ready: $message',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          ),
        );
      } else if (created != null) {
        created._onWorkerFatal(message);
      }
    });
    exitPort.listen((dynamic _) {
      if (!ready.isCompleted) {
        ready.completeError(
          ImageSdkError(
            code: ImageFailure.internal,
            operation: 'session.load',
            message: 'the browse worker isolate exited before it was ready',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          ),
        );
      } else if (created != null) {
        created._onWorkerGone();
      }
    });
    Map<String, Object?> init;
    try {
      init = await ready.future;
    } catch (e) {
      receive.close();
      errorPort.close();
      exitPort.close();
      isolate.kill(priority: Isolate.immediate);
      rethrow;
    }
    if (init['type'] == 'init-error') {
      receive.close();
      errorPort.close();
      exitPort.close();
      isolate.kill(priority: Isolate.immediate);
      throw _errorFromMap(init['error'] as Map);
    }
    final Map<String, Object?> info = init['info'] as Map<String, Object?>;
    session = QuirewiseBrowseSession._(
      init['send'] as SendPort,
      receive,
      isolate,
      errorPort,
      exitPort,
      options,
      libraryPath: info['libraryPath'] as String,
      librarySha256: info['librarySha256'] as String,
      abiVersion: info['abiVersion'] as int,
      versionString: info['versionString'] as String,
      capabilities: (info['capabilities'] as List).cast<String>(),
    );
    created = session;
    return session;
  }

  void _ensureOpen(String operation) {
    if (_closed || _closing) {
      throw ImageSdkError.closed(operation, 'the browse session');
    }
  }

  Future<Object?> _request(String op, Map<String, Object?> args, {int? id}) {
    final int rid = id ?? _nextRequestId++;
    final Completer<Object?> completer = Completer<Object?>();
    _pending[rid] = completer;
    _send.send(<String, Object?>{'op': op, 'id': rid, ...args});
    return completer.future;
  }

  void _sendOneWay(String op, Map<String, Object?> args) {
    final int rid = _nextRequestId++;
    _send.send(<String, Object?>{'op': op, 'id': rid, ...args});
  }

  void _onMessage(dynamic raw) {
    final Map<Object?, Object?> message = raw as Map<Object?, Object?>;
    final String type = message['type'] as String;
    if (type == 'reply') {
      final int id = message['id'] as int;
      final Completer<Object?>? completer = _pending.remove(id);
      if (completer == null || completer.isCompleted) {
        return;
      }
      if (message['ok'] == true) {
        completer.complete(message['value']);
      } else {
        completer.completeError(_errorFromMap(message['error'] as Map));
      }
    } else if (type == 'job') {
      _onJobMessage(message);
    }
  }

  void _onJobMessage(Map<Object?, Object?> message) {
    final int id = message['id'] as int;
    final _MainJob? record = _jobs.remove(id);
    if (record == null) {
      _releaseOwnedPayload(message['resultOwned']);
      return;
    }
    final bool alreadyDone = record.owned
        ? (record.ownedCompleter?.isCompleted ?? true)
        : record.completer.isCompleted;
    if (alreadyDone) {
      _releaseOwnedPayload(message['resultOwned']);
      return;
    }
    record.terminalState = _jobStateFromName(message['state'] as String?);
    void fail(Object error) {
      _releaseOwnedPayload(message['resultOwned']);
      if (record.owned) {
        record.ownedCompleter!.completeError(error);
      } else {
        record.completer.completeError(error);
      }
    }

    if (_closing || _closed) {
      fail(_cancelledByCloseError());
      return;
    }
    if (message['ok'] == true) {
      final _MainJob rec = record;
      final bool superseded = rec.prefetch
          ? rec.view._latestCurrentSeq != rec.currentSeqAtSubmit
          : rec.seq != rec.view._latestCurrentSeq;
      if (superseded) {
        fail(_staleError());
        return;
      }
      try {
        if (record.owned) {
          final Map<Object?, Object?> raw =
              message['resultOwned'] as Map<Object?, Object?>;
          final OwnedImageViewResult result = OwnedImageViewResult(
            rasterAddress: raw['raster'] as int,
            dataAddress: raw['data'] as int,
            size: raw['size'] as int,
            width: raw['width'] as int,
            height: raw['height'] as int,
            frame: raw['frame'] as int,
            flags: raw['flags'] as int,
            generation: raw['generation'] as int,
            decodedBytes: raw['decodedBytes'] as int,
            workingBytes: raw['workingBytes'] as int,
            outputBytes: raw['outputBytes'] as int,
            cacheBytes: raw['cacheBytes'] as int,
            release: OwnedRasterReleaser.of(libraryPath).releaseAddress,
          );
          record.ownedCompleter!.complete(result);
        } else {
          final Map<Object?, Object?> value =
              message['result'] as Map<Object?, Object?>;
          final ImageViewResult result = _decodeViewResult(value);
          _dartCopyCount += 1;
          _dartCopyBytes += result.rgba.length;
          record.completer.complete(result);
        }
      } catch (e) {
        fail(
          ImageSdkError(
            code: ImageFailure.internal,
            operation: 'job.result',
            message: 'could not decode the worker result: $e',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          ),
        );
      }
    } else {
      fail(_errorFromMap(message['error'] as Map));
    }
  }

  void _releaseOwnedPayload(Object? payload) {
    if (payload is! Map<Object?, Object?>) {
      return;
    }
    final Object? raster = payload['raster'];
    if (raster is int && raster != 0) {
      OwnedRasterReleaser.of(libraryPath).releaseAddress(raster);
    }
  }

  void _onWorkerFatal(dynamic error) {
    _workerGone = true;
    final ImageSdkError failure = ImageSdkError(
      code: ImageFailure.internal,
      operation: 'session.worker',
      message: 'the browse worker isolate failed: $error',
      detail: 'internal.state',
      status: qwiEInternal,
      statusName: 'internal',
    );
    for (final Completer<Object?> c in _pending.values) {
      if (!c.isCompleted) c.completeError(failure);
    }
    _pending.clear();
    for (final _MainJob j in _jobs.values) {
      _failMainJob(j, failure);
    }
    _jobs.clear();
    _closed = true;
  }

  /// Fails the result future of [j], whichever (legacy copy or owned) mode
  /// the job was submitted in.
  void _failMainJob(_MainJob j, Object error) {
    if (j.owned) {
      final Completer<OwnedImageViewResult>? owned = j.ownedCompleter;
      if (owned != null && !owned.isCompleted) owned.completeError(error);
      return;
    }
    if (!j.completer.isCompleted) j.completer.completeError(error);
  }

  void _onWorkerGone() {
    _workerGone = true;
    if (!_closing && !_closed) {
      final ImageSdkError failure = ImageSdkError(
        code: ImageFailure.internal,
        operation: 'session.worker',
        message: 'the browse worker isolate exited unexpectedly',
        detail: 'internal.state',
        status: qwiEInternal,
        statusName: 'internal',
      );
      for (final Completer<Object?> c in _pending.values) {
        if (!c.isCompleted) c.completeError(failure);
      }
      _pending.clear();
      for (final _MainJob j in _jobs.values) {
        _failMainJob(j, failure);
      }
      _jobs.clear();
      _closed = true;
    }
  }

  ImageSdkError _cancelledByCloseError() => ImageSdkError(
    code: ImageFailure.cancelled,
    operation: 'session.close',
    message:
        'the browse session was closed; the job was cancelled and no pixels were delivered',
    detail: 'job.cancelled',
    status: qwiECancelled,
    statusName: 'cancelled',
  );

  ImageSdkError _staleError() => ImageSdkError(
    code: ImageFailure.stale,
    operation: 'job.result',
    message:
        'the job was superseded by a newer current request on this view; no pixels were delivered',
    detail: 'job.stale',
    status: qwiEStale,
    statusName: 'stale',
  );

  // -- Async browse operations ------------------------------------------------

  /// Classifies [encoded] in the worker isolate (`probe`).
  Future<ImageSourceInfo> probe(Uint8List encoded) async {
    _ensureOpen('session.probe');
    _dartInputBytes += encoded.length;
    final Object? value = await _request('probe', <String, Object?>{
      'bytes': TransferableTypedData.fromList(<Uint8List>[encoded]),
    });
    return _decodeSourceInfo(value as Map);
  }

  /// Static per-format capability record, read in the worker (`formatCapabilities`).
  Future<ImageFormatCapabilities> formatCapabilities(String format) async {
    _ensureOpen('session.formatCapabilities');
    final Object? value = await _request('caps', <String, Object?>{
      'format': format,
    });
    return _decodeFormatCaps(value as Map);
  }

  /// Opens a browse source in the worker isolate from copied bytes.
  Future<BrowseInput> openInput(Uint8List encoded) async {
    _ensureOpen('session.openInput');
    _dartInputBytes += encoded.length;
    final Object? value = await _request('open', <String, Object?>{
      'bytes': TransferableTypedData.fromList(<Uint8List>[encoded]),
    });
    final Map<Object?, Object?> v = value as Map<Object?, Object?>;
    return BrowseInput._(
      this,
      v['id'] as int,
      _decodeSourceInfo(v['info'] as Map),
    );
  }

  /// Opens a browse source from a file path inside the worker isolate.
  ///
  /// The worker asks the native library to open and positionally read the
  /// file itself (`qwi_source_open_path`, M7), so only the native calls that
  /// actually need bytes touch the file: nothing is preloaded into the caller
  /// isolate, the encoded file is never copied whole, and the main event loop
  /// is not blocked.  The native reader is safe on executor worker threads
  /// (no Dart callback is involved), unlike the isolate-local callback of
  /// `openInputReadAt`.  [path] is a UTF-8 path, absolute or relative to the
  /// process working directory.  A missing or unopenable path fails with
  /// [ImageFailure.notFound] / `input.open_file`; an empty file with
  /// [ImageFailure.malformed] / `input.empty`; a file above the browse source
  /// cap with [ImageFailure.tooLarge] / `budget.source`.  No handle is left
  /// open on failure.
  ///
  /// The file is closed when the returned input or the session is closed.
  /// File identity is the open handle; pass a non-zero [revision] to
  /// [createView] and bump it whenever the file at [path] is replaced (a
  /// reader-backed source has no content tag, so it is never cached by
  /// content).
  ///
  /// Per-call reader counters are available from [BrowseInput.readerStats].
  Future<BrowseInput> openInputFile(String path) async {
    _ensureOpen('session.openInputFile');
    final Object? value = await _request(
      'openFile',
      <String, Object?>{'path': path},
    );
    final Map<Object?, Object?> v = value as Map<Object?, Object?>;
    return BrowseInput._(
      this,
      v['id'] as int,
      _decodeSourceInfo(v['info'] as Map),
    );
  }

  /// Creates a view over [input] in the worker isolate.
  ///
  /// With an explicit [BrowseSessionOptions.cacheBudget] (0 = zero retention,
  /// > 0 = that byte cap) the session output cache is attached automatically;
  /// in the default auto mode (`cacheBudget` null) no explicit cache is
  /// attached and the native default internal cache applies to reader-backed
  /// sources.  [revision] is the caller revision/token in the cache key; bump
  /// it whenever the file at a reader-backed path is replaced.
  Future<BrowseView> createView(
    BrowseInput input, {
    ImageOrientationPolicy orientation = ImageOrientationPolicy.apply,
    int revision = 0,
  }) async {
    _ensureOpen('session.createView');
    if (input._session != this) {
      throw ArgumentError.value(input, 'input', 'belongs to another session');
    }
    if (input.isClosed) {
      throw ImageSdkError.closed('session.createView', 'the browse input');
    }
    if (revision < 0) {
      throw ArgumentError.value(
        revision,
        'revision',
        'must be a non-negative 64-bit token',
      );
    }
    final int orientationCode = switch (orientation) {
      ImageOrientationPolicy.apply => qwiOrientationApply,
      ImageOrientationPolicy.stored => qwiOrientationStored,
      ImageOrientationPolicy.unknown => throw ArgumentError.value(
        orientation,
        'orientation',
        'unknown orientation policy',
      ),
    };
    final Object? value = await _request('viewCreate', <String, Object?>{
      'input': input._id,
      'orientation': orientationCode,
      'revision': revision,
    });
    final Map<Object?, Object?> v = value as Map<Object?, Object?>;
    return BrowseView._(this, v['id'] as int, orientation, revision);
  }

  /// Enables/disables prefetch for future submissions in the worker executor.
  Future<void> setPrefetch(bool enabled) async {
    _ensureOpen('session.setPrefetch');
    await _request('setPrefetch', <String, Object?>{'enabled': enabled});
  }

  /// Context budget caps (forwarded to `setBudget` in the worker context).
  Future<void> setBudget(ImageBudget budget) async {
    _ensureOpen('session.setBudget');
    await _request('setBudget', <String, Object?>{
      'source': budget.maxSourceBytes,
      'decoded': budget.maxDecodedBytes,
      'working': budget.maxWorkingBytes,
      'output': budget.maxOutputBytes,
      'cache': budget.maxCacheBytes,
      'liveJobs': budget.maxLiveJobs,
    });
  }

  /// Sets the total simultaneously-live native-byte budget of the worker's
  /// context (`qwi_context_set_memory_budget`, M7).
  ///
  /// 0 selects the native default (256 MiB); a positive value tightens it,
  /// for example 128 MiB for the 324 MB PNG replay.  A value above the native
  /// hard ceiling fails with [ImageFailure.outOfRange] and changes nothing.
  Future<void> setMemoryBudget(int maxTotalBytes) async {
    _ensureOpen('session.setMemoryBudget');
    if (maxTotalBytes < 0) {
      throw ArgumentError.value(
        maxTotalBytes,
        'maxTotalBytes',
        'must be non-negative (0 selects the native default)',
      );
    }
    await _request('setMemoryBudget', <String, Object?>{
      'maxTotalBytes': maxTotalBytes,
    });
  }

  /// Total session memory record of the worker's context
  /// (`qwi_context_memory_usage`, M7): effective budget, live/peak admitted
  /// bytes and live/peak in-flight reservations.
  Future<ImageMemoryUsage> memoryUsage() async {
    _ensureOpen('session.memoryUsage');
    return _decodeMemoryUsage(
      await _request('memoryUsage', <String, Object?>{}) as Map,
    );
  }

  /// Per-context native accounting from the worker's context.
  Future<ImageAccounting> accounting() async {
    _ensureOpen('session.accounting');
    return _decodeAccounting(
      await _request('accounting', <String, Object?>{}) as Map,
    );
  }

  /// Output cache stats of the session's cache.
  Future<ImageCacheStats> cacheStats() async {
    _ensureOpen('session.cacheStats');
    return _decodeCacheStats(
      await _request('cacheStats', <String, Object?>{}) as Map,
    );
  }

  /// Drops all cache entries (cumulative counters and peak_bytes are kept).
  Future<void> clearCache() async {
    _ensureOpen('session.clearCache');
    await _request('cacheClear', <String, Object?>{});
  }

  /// Changes the cache byte cap (0 disables and evicts all entries).
  Future<void> setCacheBudget(int maxBytes) async {
    _ensureOpen('session.setCacheBudget');
    if (maxBytes < 0) {
      throw ArgumentError.value(maxBytes, 'maxBytes', 'must be non-negative');
    }
    await _request('cacheSetBudget', <String, Object?>{'maxBytes': maxBytes});
  }

  /// Drops every cache entry whose source content tag is [contentTag].
  Future<void> invalidateSource(int contentTag) async {
    _ensureOpen('session.invalidateSource');
    await _request('cacheInvalidateSource', <String, Object?>{
      'contentTag': contentTag,
    });
  }

  /// Drops every cache entry whose caller revision/token equals [revision]
  /// (native `qwi_cache_invalidate_generation`).
  Future<void> invalidateRevision(int revision) async {
    _ensureOpen('session.invalidateRevision');
    await _request('cacheInvalidateRevision', <String, Object?>{
      'revision': revision,
    });
  }

  /// Waits until no job is outstanding on this session, or the deadline
  /// expires.  Returns true when drained, false on timeout.  Implemented on
  /// the caller side (no blocking call in the worker); timeoutMs 0 = just
  /// check; `qwiWaitInfinite` (0xffffffff) = no deadline.
  Future<bool> drain({int timeoutMs = 0}) async {
    _ensureOpen('session.drain');
    if (timeoutMs < 0 || timeoutMs > 0xffffffff) {
      throw ArgumentError.value(
        timeoutMs,
        'timeoutMs',
        'must fit an unsigned 32-bit timeout',
      );
    }
    final Stopwatch watch = Stopwatch()..start();
    while (_jobs.isNotEmpty) {
      if (timeoutMs != qwiWaitInfinite &&
          watch.elapsedMilliseconds >= timeoutMs) {
        return false;
      }
      await Future<void>.delayed(const Duration(milliseconds: 1));
    }
    return true;
  }

  /// Closes the session (idempotent): stops accepting new work, fails every
  /// outstanding job with [ImageFailure.cancelled] (no pixels are delivered),
  /// asks the worker to shut its native context down (cancel queued/running
  /// jobs, wait up to [timeoutMs] for the native workers to stop), releases the
  /// executor/cache/views/inputs/context, then stops the worker isolate.
  /// A second call returns the same completed future.  If the worker cannot
  /// confirm within a bounded wait the session is still closed locally.
  Future<void> close({int? timeoutMs}) {
    final Future<void>? pending = _closeFuture;
    if (pending != null) {
      return pending;
    }
    if (_closed) {
      _closeFuture = Future<void>.value();
      return _closeFuture!;
    }
    _closing = true;
    final int deadline = timeoutMs ?? options.closeTimeoutMs;
    // Fail everything still outstanding before any late worker message can
    // arrive; late messages are ignored because the records are gone.
    final ImageSdkError cancelled = _cancelledByCloseError();
    for (final _MainJob j in _jobs.values) {
      _failMainJob(j, cancelled);
    }
    _jobs.clear();
    for (final Completer<Object?> c in _pending.values) {
      if (!c.isCompleted) {
        c.completeError(
          ImageSdkError.closed('session.close', 'the browse session'),
        );
      }
    }
    _pending.clear();
    _closeFuture = _doClose(deadline);
    return _closeFuture!;
  }

  Future<void> _doClose(int deadline) async {
    bool drained = false;
    try {
      final Object? reply = await _request(
        'close',
        <String, Object?>{'timeoutMs': deadline},
      ).timeout(Duration(milliseconds: deadline + 3000), onTimeout: () => null);
      if (reply is Map && reply['drained'] == true) {
        drained = true;
      }
    } catch (_) {
      // The worker may already be gone or never answered; still close locally.
    }
    _closed = true;
    _closing = false;
    try {
      _receive.close();
    } catch (_) {}
    try {
      _errorPort.close();
    } catch (_) {}
    try {
      _exitPort.close();
    } catch (_) {}
    try {
      _isolate.kill(priority: Isolate.beforeNextEvent);
    } catch (_) {}
    if (!drained && !_workerGone) {
      // best effort; the native shutdown already cancelled every job
    }
  }
}

/// A browse source living in a [QuirewiseBrowseSession] worker isolate.
/// Its [info] is the parse-only fact record returned by `openInput`.
final class BrowseInput {
  BrowseInput._(this._session, this._id, this.info);

  final QuirewiseBrowseSession _session;
  final int _id;

  /// Parse-only facts returned when the input was opened.
  final ImageSourceInfo info;

  bool _closed = false;

  /// True once this input handle was closed or the session was closed.
  bool get isClosed => _closed || _session.isClosed;

  /// Reads the source facts again in the worker.
  Future<ImageSourceInfo> refreshInfo() async {
    _session._ensureOpen('input.info');
    if (isClosed) throw ImageSdkError.closed('input.info', 'the browse input');
    return _decodeSourceInfo(
      await _session._request('inputInfo', <String, Object?>{'input': _id})
          as Map,
    );
  }

  /// Per-index frame/page/layer facts (no pixel decode) in the worker.
  Future<ImageFrameInfo> frameInfo(int index) async {
    _session._ensureOpen('input.frameInfo');
    if (isClosed) {
      throw ImageSdkError.closed('input.frameInfo', 'the browse input');
    }
    if (index < 0 || index > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'input.frameInfo',
        message:
            'frame index $index is outside the addressable range 0 .. frameCount-1',
        detail: 'frame.index',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    return _decodeFrameInfo(
      await _session._request('inputFrame', <String, Object?>{
            'input': _id,
            'index': index,
          })
          as Map,
    );
  }

  /// Fit-down NEAREST RGBA8 thumbnail, computed in the worker isolate.
  Future<ImageThumbnail> thumbnail({
    int boxWidth = 0,
    int boxHeight = 0,
    int frame = 0,
    ImageOrientationPolicy orientation = ImageOrientationPolicy.apply,
    ImageThumbnailInterpolation interpolation =
        ImageThumbnailInterpolation.nearest,
    bool requireAlphaExact = false,
  }) async {
    _session._ensureOpen('input.thumbnail');
    if (isClosed) {
      throw ImageSdkError.closed('input.thumbnail', 'the browse input');
    }
    if (boxWidth < 0 ||
        boxWidth > 0xffffffff ||
        boxHeight < 0 ||
        boxHeight > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'input.thumbnail',
        message:
            'thumbnail box ($boxWidth x $boxHeight) must fit 32-bit pixel sizes',
        detail: 'thumbnail.box',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    if (frame < 0 || frame > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'input.thumbnail',
        message:
            'frame index $frame is outside the addressable range 0 .. frameCount-1',
        detail: 'frame.index',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    final int orientationCode = switch (orientation) {
      ImageOrientationPolicy.apply => qwiOrientationApply,
      ImageOrientationPolicy.stored => qwiOrientationStored,
      ImageOrientationPolicy.unknown => throw ArgumentError.value(
        orientation,
        'orientation',
        'unknown orientation policy',
      ),
    };
    final int interpolationCode = switch (interpolation) {
      ImageThumbnailInterpolation.nearest => qwiThumbNearest,
      ImageThumbnailInterpolation.unknown => throw ArgumentError.value(
        interpolation,
        'interpolation',
        'unknown interpolation',
      ),
    };
    final Object? value = await _session
        ._request('inputThumb', <String, Object?>{
          'input': _id,
          'boxWidth': boxWidth,
          'boxHeight': boxHeight,
          'frame': frame,
          'orientation': orientationCode,
          'interpolation': interpolationCode,
          'requireAlphaExact': requireAlphaExact,
        });
    final ImageThumbnail thumbnail = _decodeThumbnail(value as Map);
    _session._dartCopyCount += 1;
    _session._dartCopyBytes += thumbnail.rgba.length;
    return thumbnail;
  }

  /// Closes this input in the worker.  Idempotent.
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    if (!_session.isClosed) {
      try {
        await _session._request('inputClose', <String, Object?>{'input': _id});
      } on ImageSdkException {
        // closing is best effort
      }
    }
  }

  /// Handle-local positional-reader counters of this input
  /// (`qwi_source_reader_stats`, M7), read in the worker.
  ///
  /// The native library reads a path source itself (see
  /// [QuirewiseBrowseSession.openInputFile]); these counters are the native
  /// handle-local counts of reader calls, requested/supplied bytes, largest
  /// request, offset range and short reads, including the open-time header /
  /// directory reads.  With [reset] true the snapshot is taken and the native
  /// counters (and the requested/read bytes in [refreshInfo]) are cleared.
  /// A byte-backed input opened with [QuirewiseBrowseSession.openInput] has no
  /// positional reader and reports zero calls.
  Future<ImageReaderStats> readerStats({bool reset = false}) async {
    _session._ensureOpen('input.readerStats');
    if (isClosed) {
      throw ImageSdkError.closed('input.readerStats', 'the browse input');
    }
    return _decodeReaderStats(
      await _session._request('inputReaderStats', <String, Object?>{
            'input': _id,
            'reset': reset,
          })
          as Map,
    );
  }
}

/// A view living in the [QuirewiseBrowseSession] worker isolate.
final class BrowseView {
  BrowseView._(this._session, this._id, this.orientation, this.revision);

  final QuirewiseBrowseSession _session;
  final int _id;

  /// Orientation policy given at creation.
  final ImageOrientationPolicy orientation;

  /// Caller revision/token in the output-cache key.
  final int revision;

  bool _closed = false;
  int _seq = 0;
  int _latestCurrentSeq = 0;

  /// True once this view handle was closed or the session was closed.
  bool get isClosed => _closed || _session.isClosed;

  /// Reports the cost/geometry of [request] without decoding (in the worker).
  Future<ImageViewCost> estimate(ImageViewRequest request) async {
    _session._ensureOpen('view.estimate');
    if (isClosed) {
      throw ImageSdkError.closed('view.estimate', 'the browse view');
    }
    checkImageViewRequest(request, 'view.estimate');
    return _decodeCost(
      await _session._request('viewEstimate', <String, Object?>{
            'view': _id,
            'request': _encodeRequest(request),
          })
          as Map,
    );
  }

  /// Reports the decode path a render of [request] would take in the worker
  /// (`qwi_view_path`, M7) without decoding or allocating pixels.  See
  /// [ImageViewPath].
  Future<ImageViewPath> path(ImageViewRequest request) async {
    _session._ensureOpen('view.path');
    if (isClosed) {
      throw ImageSdkError.closed('view.path', 'the browse view');
    }
    checkImageViewRequest(request, 'view.path');
    return _decodePath(
      await _session._request('viewPath', <String, Object?>{
            'view': _id,
            'request': _encodeRequest(request),
          })
          as Map,
    );
  }

  /// Submits [request] to the worker executor.  A current submission
  /// (`prefetch: false`) becomes the newest request of this view: every earlier
  /// current job on it becomes stale immediately at the caller and its result
  /// future completes with [ImageFailure.stale] (never pixels).  A prefetch
  /// submission requires prefetch enabled on the session executor; it does
  /// not supersede current work and becomes stale as soon as a later current
  /// request is submitted on this view.
  Future<BrowseJob> submit(
    ImageViewRequest request, {
    bool prefetch = false,
  }) async {
    _session._ensureOpen('view.submit');
    if (isClosed) throw ImageSdkError.closed('view.submit', 'the browse view');
    checkImageViewRequest(request, 'view.submit');
    final int jobId = _session._nextJobId++;
    final int seq;
    if (prefetch) {
      seq = _seq;
    } else {
      _seq += 1;
      _latestCurrentSeq = _seq;
      seq = _seq;
    }
    final _MainJob record = _MainJob(
      view: this,
      seq: seq,
      prefetch: prefetch,
      currentSeqAtSubmit: _latestCurrentSeq,
      completer: Completer<ImageViewResult>(),
    );
    _session._jobs[jobId] = record;
    try {
      await _session._request('viewSubmit', <String, Object?>{
        'view': _id,
        'request': _encodeRequest(request),
        'prefetch': prefetch,
        'owned': false,
      }, id: jobId);
    } on ImageSdkException {
      _session._jobs.remove(jobId);
      rethrow;
    }
    return BrowseJob._(this, jobId, prefetch, seq, record);
  }

  /// Submits a current request and awaits its result.  Shorthand for
  /// `(await submit(request)).result`.
  Future<ImageViewResult> render(ImageViewRequest request) async {
    final BrowseJob job = await submit(request);
    return job.result;
  }

  /// Like [submit], but the rendered tile is delivered as an
  /// [OwnedImageViewResult] whose RGBA8 pixels stay in native memory (no
  /// Dart-heap pixel copy).  Dispose the result after use.  Requires a native
  /// library exporting the owned-raster symbols.
  Future<BrowseOwnedJob> submitOwned(
    ImageViewRequest request, {
    bool prefetch = false,
  }) async {
    _session._ensureOpen('view.submitOwned');
    if (isClosed) throw ImageSdkError.closed('view.submitOwned', 'the browse view');
    checkImageViewRequest(request, 'view.submitOwned');
    final int jobId = _session._nextJobId++;
    final int seq;
    if (prefetch) {
      seq = _seq;
    } else {
      _seq += 1;
      _latestCurrentSeq = _seq;
      seq = _seq;
    }
    final _MainJob record = _MainJob(
      view: this,
      seq: seq,
      prefetch: prefetch,
      currentSeqAtSubmit: _latestCurrentSeq,
      completer: Completer<ImageViewResult>(),
      owned: true,
      ownedCompleter: Completer<OwnedImageViewResult>(),
    );
    _session._jobs[jobId] = record;
    try {
      await _session._request('viewSubmit', <String, Object?>{
        'view': _id,
        'request': _encodeRequest(request),
        'prefetch': prefetch,
        'owned': true,
      }, id: jobId);
    } on ImageSdkException {
      _session._jobs.remove(jobId);
      rethrow;
    }
    return BrowseOwnedJob._(this, jobId, prefetch, seq, record);
  }

  /// Closes the view handle in the worker.  Jobs already submitted keep
  /// their native view reference and can still complete; closing the session
  /// cancels them.
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    if (!_session.isClosed) {
      try {
        await _session._request('viewClose', <String, Object?>{'view': _id});
      } on ImageSdkException {
        // closing is best effort
      }
    }
  }
}

/// Handle of one job submitted to a [BrowseView] in a browse session.
final class BrowseJob {
  BrowseJob._(this.view, this.id, this.prefetch, this.seq, this._record);

  /// The view the request was submitted on.
  final BrowseView view;

  /// Caller-side job id.
  final int id;

  /// True when this was a prefetch submission.
  final bool prefetch;

  /// Per-view caller sequence (0 for prefetch).
  final int seq;

  final _MainJob _record;

  /// Completes with the Dart-owned RGBA8 result when this job is the newest
  /// current request of its view and succeeded, or with [ImageSdkException]:
  /// [ImageFailure.stale] / `job.stale` when superseded, [ImageFailure.cancelled]
  /// / `job.cancelled` when cancelled or closed, or the native job failure.
  Future<ImageViewResult> get result => _record.completer.future;

  /// Worker-reported terminal state once the result message arrived (null
  /// before).  Useful to observe out-of-order completion: a job can report
  /// `succeeded` here while its [result] fails with stale because a newer
  /// current request was submitted before the result was delivered.
  ImageJobState? get terminalState => _record.terminalState;

  /// Requests cancellation without waiting.  The cancel message goes to the
  /// worker isolate's control path immediately; the worker calls the native
  /// atomic `qwi_job_cancel` (queued → cancelled immediately; running → the
  /// decoder aborts at its next poll/boundary).
  void cancel() {
    if (_record.completer.isCompleted) {
      return;
    }
    _session._sendOneWay('jobCancel', <String, Object?>{'job': id});
  }

  /// Non-blocking state query (worker round-trip).  Returns the last known
  /// terminal state once the result has been delivered.
  Future<ImageJobState> poll() async {
    final ImageJobState? terminal = _record.terminalState;
    if (terminal != null) {
      return terminal;
    }
    final Object? value = await _session._request('jobPoll', <String, Object?>{
      'job': id,
    });
    return _jobStateFromName(value as String); // ignore: unnecessary_cast
  }

  QuirewiseBrowseSession get _session => view._session;
}

/// Handle of one owned-result job submitted with [BrowseView.submitOwned].
final class BrowseOwnedJob {
  BrowseOwnedJob._(this.view, this.id, this.prefetch, this.seq, this._record);

  final BrowseView view;
  final int id;
  final bool prefetch;
  final int seq;
  final _MainJob _record;

  /// Completes with the zero-copy [OwnedImageViewResult] when this job is the
  /// newest current request of its view and succeeded, or with
  /// [ImageSdkException] (stale / cancelled / native failure).  Dispose the
  /// result after use.
  Future<OwnedImageViewResult> get result => _record.ownedCompleter!.future;

  ImageJobState? get terminalState => _record.terminalState;

  void cancel() {
    if (_record.ownedCompleter!.isCompleted) {
      return;
    }
    view._session._sendOneWay('jobCancel', <String, Object?>{'job': id});
  }

  Future<ImageJobState> poll() async {
    final ImageJobState? terminal = _record.terminalState;
    if (terminal != null) {
      return terminal;
    }
    final Object? value = await view._session._request('jobPoll', <String, Object?>{
      'job': id,
    });
    return _jobStateFromName(value as String);
  }
}

class _MainJob {
  _MainJob({
    required this.view,
    required this.seq,
    required this.prefetch,
    required this.currentSeqAtSubmit,
    required this.completer,
    this.owned = false,
    this.ownedCompleter,
  });

  final BrowseView view;
  final int seq;
  final bool prefetch;
  final int currentSeqAtSubmit;
  final Completer<ImageViewResult> completer;
  final bool owned;
  final Completer<OwnedImageViewResult>? ownedCompleter;
  ImageJobState? terminalState;
}

// ---------------------------------------------------------------------------
// Encoding helpers (same file, used by both isolates)
// ---------------------------------------------------------------------------

ImageFailure _failureFromName(String name) {
  for (final ImageFailure f in ImageFailure.values) {
    if (f.name == name) return f;
  }
  return ImageFailure.internal;
}

Map<String, Object?> _errorToMap(Object error, String operation) {
  if (error is ImageSdkError) {
    return <String, Object?>{
      'code': error.code.name,
      'operation': error.operation,
      'message': error.message,
      'detail': error.detail,
      'status': error.status,
      'statusName': error.statusName,
    };
  }
  if (error is ImageSdkException) {
    return <String, Object?>{
      'code': error.code.name,
      'operation': error.operation,
      'message': error.message,
      'detail': error.detail,
      'status': 0,
      'statusName': '',
    };
  }
  return <String, Object?>{
    'code': ImageFailure.internal.name,
    'operation': operation,
    'message': '$error',
    'detail': 'internal.state',
    'status': qwiEInternal,
    'statusName': 'internal',
  };
}

ImageSdkError _errorFromMap(Map<Object?, Object?> m) => ImageSdkError(
  code: _failureFromName(m['code'] as String? ?? 'internal'),
  operation: m['operation'] as String? ?? 'browse',
  message: m['message'] as String? ?? '',
  detail: m['detail'] as String? ?? '',
  status: m['status'] as int? ?? 0,
  statusName: m['statusName'] as String? ?? '',
);

ImageJobState _jobStateFromName(String? name) {
  if (name == null) return ImageJobState.unknown;
  for (final ImageJobState s in ImageJobState.values) {
    if (s.name == name) return s;
  }
  return ImageJobState.unknown;
}

Map<String, Object?> _encodeRequest(ImageViewRequest r) => <String, Object?>{
  'viewportWidth': r.viewportWidth,
  'viewportHeight': r.viewportHeight,
  'tileX': r.tileX,
  'tileY': r.tileY,
  'tileWidth': r.tileWidth,
  'tileHeight': r.tileHeight,
  'scaleNumerator': r.scaleNumerator,
  'scaleDenominator': r.scaleDenominator,
  'originXQ32': r.originXQ32,
  'originYQ32': r.originYQ32,
  'frame': r.frame,
};

ImageViewRequest _decodeRequest(Map<Object?, Object?> m) => ImageViewRequest(
  viewportWidth: m['viewportWidth'] as int,
  viewportHeight: m['viewportHeight'] as int,
  tileX: m['tileX'] as int,
  tileY: m['tileY'] as int,
  tileWidth: m['tileWidth'] as int,
  tileHeight: m['tileHeight'] as int,
  scaleNumerator: m['scaleNumerator'] as int,
  scaleDenominator: m['scaleDenominator'] as int,
  originXQ32: m['originXQ32'] as int,
  originYQ32: m['originYQ32'] as int,
  frame: m['frame'] as int,
);

Map<String, Object?> _encodeSourceInfo(ImageSourceInfo s) => <String, Object?>{
  'format': s.format,
  'detect': s.detect.name,
  'sequenceKind': s.sequenceKind.name,
  'defaultRole': s.defaultRole.name,
  'alpha': s.alpha.name,
  'colourPolicy': s.colourPolicy.name,
  'storedWidth': s.storedWidth,
  'storedHeight': s.storedHeight,
  'displayWidth': s.displayWidth,
  'displayHeight': s.displayHeight,
  'orientation': s.orientation,
  'bitDepth': s.bitDepth,
  'channels': s.channels,
  'frameCount': s.frameCount,
  'animationFrameCount': s.animationFrameCount,
  'pageCount': s.pageCount,
  'layerCount': s.layerCount,
  'hasCover': s.hasCover,
  'hasEmbeddedThumbnail': s.hasEmbeddedThumbnail,
  'flags': s.flags,
  'operations': s.operations,
  'limitations': s.limitations,
  'totalBytes': s.totalBytes,
  'contentTag': s.contentTag,
  'requestedBytes': s.requestedBytes,
  'readBytes': s.readBytes,
};

T _enumByName<T extends Enum>(List<T> values, Object? name, T fallback) {
  if (name is String) {
    for (final T v in values) {
      if (v.name == name) return v;
    }
  }
  return fallback;
}

ImageSourceInfo _decodeSourceInfo(Map<Object?, Object?> m) => ImageSourceInfo(
  detect: _enumByName(
    ImageDetection.values,
    m['detect'],
    ImageDetection.unknown,
  ),
  sequenceKind: _enumByName(
    ImageSequenceKind.values,
    m['sequenceKind'],
    ImageSequenceKind.unknown,
  ),
  defaultRole: _enumByName(
    ImageDefaultRole.values,
    m['defaultRole'],
    ImageDefaultRole.unknown,
  ),
  alpha: _enumByName(ImageAlphaKind.values, m['alpha'], ImageAlphaKind.unknown),
  colourPolicy: _enumByName(
    ImageColourPolicy.values,
    m['colourPolicy'],
    ImageColourPolicy.unknown,
  ),
  storedWidth: m['storedWidth'] as int,
  storedHeight: m['storedHeight'] as int,
  displayWidth: m['displayWidth'] as int,
  displayHeight: m['displayHeight'] as int,
  orientation: m['orientation'] as int,
  bitDepth: m['bitDepth'] as int,
  channels: m['channels'] as int,
  frameCount: m['frameCount'] as int,
  animationFrameCount: m['animationFrameCount'] as int,
  pageCount: m['pageCount'] as int,
  layerCount: m['layerCount'] as int,
  hasCover: m['hasCover'] as bool,
  hasEmbeddedThumbnail: m['hasEmbeddedThumbnail'] as bool,
  flags: m['flags'] as int,
  operations: m['operations'] as int,
  limitations: m['limitations'] as int,
  totalBytes: m['totalBytes'] as int,
  contentTag: m['contentTag'] as int,
  requestedBytes: m['requestedBytes'] as int,
  readBytes: m['readBytes'] as int,
  format: m['format'] as String,
);

Map<String, Object?> _encodeFrameInfo(ImageFrameInfo f) => <String, Object?>{
  'index': f.index,
  'kind': f.kind.name,
  'x': f.x,
  'y': f.y,
  'width': f.width,
  'height': f.height,
  'displayWidth': f.displayWidth,
  'displayHeight': f.displayHeight,
  'delayMs': f.delayMs,
  'loops': f.loops,
  'hasLoop': f.hasLoop,
};

ImageFrameInfo _decodeFrameInfo(Map<Object?, Object?> m) => ImageFrameInfo(
  index: m['index'] as int,
  kind: _enumByName(ImageFrameKind.values, m['kind'], ImageFrameKind.unknown),
  x: m['x'] as int,
  y: m['y'] as int,
  width: m['width'] as int,
  height: m['height'] as int,
  displayWidth: m['displayWidth'] as int,
  displayHeight: m['displayHeight'] as int,
  delayMs: m['delayMs'] as int,
  loops: m['loops'] as int,
  hasLoop: m['hasLoop'] as bool,
);

Map<String, Object?> _encodeFormatCaps(ImageFormatCapabilities c) =>
    <String, Object?>{
      'format': c.format,
      'flags': c.flags,
      'operations': c.operations,
      'limitations': c.limitations,
      'colourPolicy': c.colourPolicy.name,
    };

ImageFormatCapabilities _decodeFormatCaps(Map<Object?, Object?> m) =>
    ImageFormatCapabilities(
      format: m['format'] as String,
      flags: m['flags'] as int,
      operations: m['operations'] as int,
      limitations: m['limitations'] as int,
      colourPolicy: _enumByName(
        ImageColourPolicy.values,
        m['colourPolicy'],
        ImageColourPolicy.unknown,
      ),
    );

Map<String, Object?> _encodeThumbnail(ImageThumbnail t) => <String, Object?>{
  'width': t.width,
  'height': t.height,
  'frame': t.frame,
  'source': t.source.name,
  'orientationApplied': t.orientationApplied,
  'interpolation': t.interpolation.name,
  'colourPolicy': t.colourPolicy.name,
  'limitations': t.limitations,
  'decodedBytes': t.decodedBytes,
  'outputBytes': t.outputBytes,
  'rgba': TransferableTypedData.fromList(<Uint8List>[t.rgba]),
};

ImageThumbnail _decodeThumbnail(Map<Object?, Object?> m) {
  final Uint8List rgba = (m['rgba'] as TransferableTypedData)
      .materialize()
      .asUint8List();
  return ImageThumbnail(
    raster: (width: m['width'] as int, height: m['height'] as int, rgba: rgba),
    frame: m['frame'] as int,
    source: _enumByName(
      ImageThumbnailSource.values,
      m['source'],
      ImageThumbnailSource.unknown,
    ),
    orientationApplied: m['orientationApplied'] as bool,
    interpolation: _enumByName(
      ImageThumbnailInterpolation.values,
      m['interpolation'],
      ImageThumbnailInterpolation.unknown,
    ),
    colourPolicy: _enumByName(
      ImageColourPolicy.values,
      m['colourPolicy'],
      ImageColourPolicy.unknown,
    ),
    limitations: m['limitations'] as int,
    decodedBytes: m['decodedBytes'] as int,
    outputBytes: m['outputBytes'] as int,
  );
}

Map<String, Object?> _encodeViewResult(ImageViewResult r) => <String, Object?>{
  'width': r.width,
  'height': r.height,
  'frame': r.frame,
  'flags': r.flags,
  'generation': r.generation,
  'decodedBytes': r.decodedBytes,
  'workingBytes': r.workingBytes,
  'outputBytes': r.outputBytes,
  'cacheBytes': r.cacheBytes,
  'rgba': TransferableTypedData.fromList(<Uint8List>[r.rgba]),
};

ImageViewResult _decodeViewResult(Map<Object?, Object?> m) {
  final Uint8List rgba = (m['rgba'] as TransferableTypedData)
      .materialize()
      .asUint8List();
  return ImageViewResult(
    raster: (width: m['width'] as int, height: m['height'] as int, rgba: rgba),
    frame: m['frame'] as int,
    flags: m['flags'] as int,
    generation: m['generation'] as int,
    decodedBytes: m['decodedBytes'] as int,
    workingBytes: m['workingBytes'] as int,
    outputBytes: m['outputBytes'] as int,
    cacheBytes: m['cacheBytes'] as int,
  );
}

Map<String, Object?> _encodeCost(ImageViewCost c) => <String, Object?>{
  'frame': c.frame,
  'flags': c.flags,
  'decodedWidth': c.decodedWidth,
  'decodedHeight': c.decodedHeight,
  'displayWidth': c.displayWidth,
  'displayHeight': c.displayHeight,
  'scaledWidth': c.scaledWidth,
  'scaledHeight': c.scaledHeight,
  'outputWidth': c.outputWidth,
  'outputHeight': c.outputHeight,
  'decodedBytes': c.decodedBytes,
  'workingBytes': c.workingBytes,
  'outputBytes': c.outputBytes,
  'cacheBytes': c.cacheBytes,
};

ImageViewCost _decodeCost(Map<Object?, Object?> m) => ImageViewCost(
  frame: m['frame'] as int,
  flags: m['flags'] as int,
  decodedWidth: m['decodedWidth'] as int,
  decodedHeight: m['decodedHeight'] as int,
  displayWidth: m['displayWidth'] as int,
  displayHeight: m['displayHeight'] as int,
  scaledWidth: m['scaledWidth'] as int,
  scaledHeight: m['scaledHeight'] as int,
  outputWidth: m['outputWidth'] as int,
  outputHeight: m['outputHeight'] as int,
  decodedBytes: m['decodedBytes'] as int,
  workingBytes: m['workingBytes'] as int,
  outputBytes: m['outputBytes'] as int,
  cacheBytes: m['cacheBytes'] as int,
);

Map<String, Object?> _encodeCacheStats(ImageCacheStats s) => <String, Object?>{
  'hits': s.hits,
  'misses': s.misses,
  'evictions': s.evictions,
  'entries': s.entries,
  'bytes': s.bytes,
  'peakBytes': s.peakBytes,
  'stores': s.stores,
  'rejectedTooLarge': s.rejectedTooLarge,
  'invalidations': s.invalidations,
  'maxBytes': s.maxBytes,
  'maxEntries': s.maxEntries,
  'maxEntryBytes': s.maxEntryBytes,
};

ImageCacheStats _decodeCacheStats(Map<Object?, Object?> m) => ImageCacheStats(
  hits: m['hits'] as int,
  misses: m['misses'] as int,
  evictions: m['evictions'] as int,
  entries: m['entries'] as int,
  bytes: m['bytes'] as int,
  peakBytes: m['peakBytes'] as int,
  stores: m['stores'] as int,
  rejectedTooLarge: m['rejectedTooLarge'] as int,
  invalidations: m['invalidations'] as int,
  maxBytes: m['maxBytes'] as int,
  maxEntries: m['maxEntries'] as int,
  maxEntryBytes: m['maxEntryBytes'] as int,
);

Map<String, Object?> _encodeAccounting(ImageAccounting a) => <String, Object?>{
  'flags': a.flags,
  'sourceLive': a.sourceLive,
  'sourcePeak': a.sourcePeak,
  'decodedLive': a.decodedLive,
  'decodedPeak': a.decodedPeak,
  'workingLive': a.workingLive,
  'workingPeak': a.workingPeak,
  'cacheLive': a.cacheLive,
  'cachePeak': a.cachePeak,
  'outputLive': a.outputLive,
  'outputPeak': a.outputPeak,
  'jobMetadataLive': a.jobMetadataLive,
  'jobMetadataPeak': a.jobMetadataPeak,
  'cacheHits': a.cacheHits,
  'cacheMisses': a.cacheMisses,
  'cacheEvictions': a.cacheEvictions,
  'decodeCalls': a.decodeCalls,
  'copyCalls': a.copyCalls,
  'scratchPeakBytes': a.scratchPeakBytes,
};

ImageAccounting _decodeAccounting(Map<Object?, Object?> m) => ImageAccounting(
  flags: m['flags'] as int,
  sourceLive: m['sourceLive'] as int,
  sourcePeak: m['sourcePeak'] as int,
  decodedLive: m['decodedLive'] as int,
  decodedPeak: m['decodedPeak'] as int,
  workingLive: m['workingLive'] as int,
  workingPeak: m['workingPeak'] as int,
  cacheLive: m['cacheLive'] as int,
  cachePeak: m['cachePeak'] as int,
  outputLive: m['outputLive'] as int,
  outputPeak: m['outputPeak'] as int,
  jobMetadataLive: m['jobMetadataLive'] as int,
  jobMetadataPeak: m['jobMetadataPeak'] as int,
  cacheHits: m['cacheHits'] as int,
  cacheMisses: m['cacheMisses'] as int,
  cacheEvictions: m['cacheEvictions'] as int,
  decodeCalls: m['decodeCalls'] as int,
  copyCalls: m['copyCalls'] as int,
  scratchPeakBytes: m['scratchPeakBytes'] as int,
);

Map<String, Object?> _encodePath(ImageViewPath p) => <String, Object?>{
  'path': p.path,
  'fallback': p.fallback,
  'nativeRegion': p.nativeRegion,
  'workingBytes': p.workingBytes,
  'outputBytes': p.outputBytes,
  'scanRows': p.scanRows,
};

ImageViewPath _decodePath(Map<Object?, Object?> m) => ImageViewPath(
  path: m['path'] as int,
  fallback: m['fallback'] as int,
  nativeRegion: m['nativeRegion'] as int,
  workingBytes: m['workingBytes'] as int,
  outputBytes: m['outputBytes'] as int,
  scanRows: m['scanRows'] as int,
);

Map<String, Object?> _encodeMemoryUsage(ImageMemoryUsage u) => <String, Object?>{
  'flags': u.flags,
  'budgetBytes': u.budgetBytes,
  'totalLive': u.totalLive,
  'totalPeak': u.totalPeak,
  'reservedLive': u.reservedLive,
  'reservedPeak': u.reservedPeak,
  'sourceLive': u.sourceLive,
  'decodedLive': u.decodedLive,
  'workingLive': u.workingLive,
  'cacheLive': u.cacheLive,
  'outputLive': u.outputLive,
  'jobLive': u.jobLive,
  'sourcePeak': u.sourcePeak,
  'decodedPeak': u.decodedPeak,
  'workingPeak': u.workingPeak,
  'cachePeak': u.cachePeak,
  'outputPeak': u.outputPeak,
  'jobPeak': u.jobPeak,
  'scratchPeakBytes': u.scratchPeakBytes,
};

ImageMemoryUsage _decodeMemoryUsage(Map<Object?, Object?> m) => ImageMemoryUsage(
  flags: m['flags'] as int,
  budgetBytes: m['budgetBytes'] as int,
  totalLive: m['totalLive'] as int,
  totalPeak: m['totalPeak'] as int,
  reservedLive: m['reservedLive'] as int,
  reservedPeak: m['reservedPeak'] as int,
  sourceLive: m['sourceLive'] as int,
  decodedLive: m['decodedLive'] as int,
  workingLive: m['workingLive'] as int,
  cacheLive: m['cacheLive'] as int,
  outputLive: m['outputLive'] as int,
  jobLive: m['jobLive'] as int,
  sourcePeak: m['sourcePeak'] as int,
  decodedPeak: m['decodedPeak'] as int,
  workingPeak: m['workingPeak'] as int,
  cachePeak: m['cachePeak'] as int,
  outputPeak: m['outputPeak'] as int,
  jobPeak: m['jobPeak'] as int,
  scratchPeakBytes: m['scratchPeakBytes'] as int,
);

ImageReaderStats _decodeReaderStats(Map<Object?, Object?> m) => ImageReaderStats(
  calls: m['calls'] as int,
  requestedBytes: m['requestedBytes'] as int,
  bytes: m['bytes'] as int,
  maxRequest: m['maxRequest'] as int,
  minOffset: m['minOffset'] as int,
  maxEnd: m['maxEnd'] as int,
  shortReads: m['shortReads'] as int,
);

Map<String, Object?> _encodeReaderStats(ImageReaderStats s) => <String, Object?>{
  'calls': s.calls,
  'requestedBytes': s.requestedBytes,
  'bytes': s.bytes,
  'maxRequest': s.maxRequest,
  'minOffset': s.minOffset,
  'maxEnd': s.maxEnd,
  'shortReads': s.shortReads,
};

// ---------------------------------------------------------------------------
// Worker isolate
// ---------------------------------------------------------------------------

class _WorkerJob {
  _WorkerJob(this.id, this.job, this.owned);
  final int id;
  final ImageJob job;
  final bool owned;
}

class _WorkerState {
  _WorkerState(this.toMain, this.runtime, this.executor, this.cache,
      {required this.explicitCache});
  final SendPort toMain;
  final QuirewiseImageRuntime runtime;
  final ImageExecutor executor;
  final ImageCache cache;
  /// True when the session was configured with an explicit cacheBudget
  /// (including 0 = zero retention); false for the auto mode, where views are
  /// created without an explicit cache so the native default internal cache
  /// applies to reader-backed sources.
  final bool explicitCache;
  final Map<int, ImageInput> inputs = <int, ImageInput>{};
  final Map<int, ImageView> views = <int, ImageView>{};
  final Map<int, _WorkerJob> jobs = <int, _WorkerJob>{};
  final Map<int, String> finishedStates = <int, String>{};
  int nextInput = 1;
  int nextView = 1;
  Timer? ticker;

  void send(Map<String, Object?> m) => toMain.send(m);

  void replyOk(int id, [Object? value]) {
    send(<String, Object?>{
      'type': 'reply',
      'id': id,
      'ok': true,
      'value': value,
    });
  }

  void replyError(int id, Object error, String operation) {
    send(<String, Object?>{
      'type': 'reply',
      'id': id,
      'ok': false,
      'error': _errorToMap(error, operation),
    });
  }

  void tick() {
    if (jobs.isEmpty) return;
    final List<_WorkerJob> done = <_WorkerJob>[];
    for (final _WorkerJob rec in jobs.values.toList(growable: false)) {
      ImageJobState state;
      try {
        state = rec.job.poll();
      } catch (e) {
        done.add(rec);
        finishedStates[rec.id] = ImageJobState.failed.name;
        send(<String, Object?>{
          'type': 'job',
          'id': rec.id,
          'ok': false,
          'state': ImageJobState.failed.name,
          'error': _errorToMap(e, 'job.poll'),
        });
        continue;
      }
      if (!state.isTerminal) continue;
      done.add(rec);
      finishedStates[rec.id] = state.name;
      try {
        if (rec.owned) {
          final ({
            int rasterAddress,
            int dataAddress,
            int size,
            int width,
            int height,
            int frame,
            int flags,
            int generation,
            int decodedBytes,
            int workingBytes,
            int outputBytes,
            int cacheBytes,
          }) r = rec.job.resultOwnedAddress();
          send(<String, Object?>{
            'type': 'job',
            'id': rec.id,
            'ok': true,
            'state': state.name,
            'resultOwned': <String, Object?>{
              'raster': r.rasterAddress,
              'data': r.dataAddress,
              'size': r.size,
              'width': r.width,
              'height': r.height,
              'frame': r.frame,
              'flags': r.flags,
              'generation': r.generation,
              'decodedBytes': r.decodedBytes,
              'workingBytes': r.workingBytes,
              'outputBytes': r.outputBytes,
              'cacheBytes': r.cacheBytes,
            },
          });
        } else {
          final ImageViewResult r = rec.job.result();
          send(<String, Object?>{
            'type': 'job',
            'id': rec.id,
            'ok': true,
            'state': state.name,
            'result': _encodeViewResult(r),
          });
        }
      } on ImageSdkException catch (e) {
        send(<String, Object?>{
          'type': 'job',
          'id': rec.id,
          'ok': false,
          'state': state.name,
          'error': _errorToMap(e, 'job.result'),
        });
      } catch (e) {
        send(<String, Object?>{
          'type': 'job',
          'id': rec.id,
          'ok': false,
          'state': state.name,
          'error': _errorToMap(e, 'job.result'),
        });
      }
    }
    for (final _WorkerJob rec in done) {
      jobs.remove(rec.id);
      unawaited(rec.job.close());
    }
  }
}

/// Worker isolate entry: loads its own native runtime/context, creates the
/// executor + output cache, then serves command messages on its event loop.
/// The event loop never blocks on a native decode: jobs are polled with
/// non-blocking qwi_job_poll on a short timer, so cancel/close messages are
/// handled promptly even while native workers are busy.
Future<void> _browseWorkerEntry(Map<String, Object?> init) async {
  final SendPort toMain = init['send'] as SendPort;
  final String libraryPath = init['libraryPath'] as String;
  final Map<Object?, Object?> opts = init['options'] as Map<Object?, Object?>;
  final ReceivePort commands = ReceivePort();
  try {
    final QuirewiseImageRuntime runtime = QuirewiseImageRuntime.load(
      libraryPath: libraryPath,
    );
    final int? configuredCacheBudget = opts['cacheBudget'] as int?;
    final ImageCache cache = runtime.createCache(
      maxBytes: configuredCacheBudget ?? 0,
      maxEntries: opts['cacheMaxEntries'] as int,
      maxEntryBytes: opts['cacheMaxEntryBytes'] as int,
    );
    final ImageExecutor executor = runtime.createExecutor(
      workers: opts['workers'] as int,
      queueDepth: opts['queueDepth'] as int,
      prefetch: opts['prefetch'] as bool,
      maxLiveJobs: opts['maxLiveJobs'] as int,
    );
    final _WorkerState state = _WorkerState(
      toMain,
      runtime,
      executor,
      cache,
      explicitCache: configuredCacheBudget != null,
    );
    commands.listen((dynamic raw) {
      unawaited(_handleCommand(state, raw as Map<Object?, Object?>));
    });
    state.ticker = Timer.periodic(
      const Duration(milliseconds: 1),
      (_) => state.tick(),
    );
    toMain.send(<String, Object?>{
      'type': 'ready',
      'send': commands.sendPort,
      'info': <String, Object?>{
        'libraryPath': runtime.libraryPath,
        'librarySha256': runtime.librarySha256,
        'abiVersion': runtime.abiVersion,
        'versionString': runtime.versionString,
        'capabilities': runtime.capabilities,
      },
    });
  } catch (e) {
    toMain.send(<String, Object?>{
      'type': 'init-error',
      'error': _errorToMap(e, 'session.load'),
    });
    try {
      commands.close();
    } catch (_) {}
  }
}

Future<void> _handleCommand(_WorkerState st, Map<Object?, Object?> m) async {
  final String op = m['op'] as String;
  final int id = m['id'] as int;
  try {
    switch (op) {
      case 'probe':
        final Uint8List bytes = (m['bytes'] as TransferableTypedData)
            .materialize()
            .asUint8List();
        st.replyOk(id, _encodeSourceInfo(await st.runtime.probe(bytes)));
      case 'caps':
        st.replyOk(
          id,
          _encodeFormatCaps(
            st.runtime.formatCapabilities(m['format'] as String),
          ),
        );
      case 'open':
        final Uint8List bytes = (m['bytes'] as TransferableTypedData)
            .materialize()
            .asUint8List();
        final ImageInput input = await st.runtime.openInput(bytes);
        final int inputId = st.nextInput++;
        st.inputs[inputId] = input;
        final ImageSourceInfo info = await input.info();
        st.replyOk(id, <String, Object?>{
          'id': inputId,
          'info': _encodeSourceInfo(info),
        });
      case 'openFile':
        final String path = m['path'] as String;
        // The native library opens and positionally reads the file itself
        // (qwi_source_open_path), so executor worker threads never call back
        // into this isolate's Dart code and no bytes pass through Dart.
        ImageInput? input;
        try {
          input = await st.runtime.openInputPath(path);
          final ImageSourceInfo info = await input.info();
          final int inputId = st.nextInput++;
          final Map<String, Object?> payload = <String, Object?>{
            'id': inputId,
            'info': _encodeSourceInfo(info),
          };
          st.inputs[inputId] = input;
          input = null;
          st.replyOk(id, payload);
        } finally {
          // Opening/info failed after the native source was created: release
          // it (the native close also closes the file) so nothing leaks.
          final ImageInput? failed = input;
          if (failed != null) {
            try {
              await failed.close();
            } catch (_) {}
          }
        }
      case 'inputInfo':
        final ImageInput input = st.inputs[m['input'] as int]!;
        st.replyOk(id, _encodeSourceInfo(await input.info()));
      case 'inputFrame':
        final ImageInput input = st.inputs[m['input'] as int]!;
        st.replyOk(
          id,
          _encodeFrameInfo(await input.frameInfo(m['index'] as int)),
        );
      case 'inputThumb':
        final ImageInput input = st.inputs[m['input'] as int]!;
        final ImageThumbnail t = await input.thumbnail(
          boxWidth: m['boxWidth'] as int,
          boxHeight: m['boxHeight'] as int,
          frame: m['frame'] as int,
          orientation: (m['orientation'] as int) == qwiOrientationApply
              ? ImageOrientationPolicy.apply
              : ImageOrientationPolicy.stored,
          interpolation: (m['interpolation'] as int) == qwiThumbNearest
              ? ImageThumbnailInterpolation.nearest
              : ImageThumbnailInterpolation.unknown,
          requireAlphaExact: m['requireAlphaExact'] as bool,
        );
        st.replyOk(id, _encodeThumbnail(t));
      case 'inputClose':
        final int closeId = m['input'] as int;
        final ImageInput? input = st.inputs.remove(closeId);
        if (input != null) await input.close();
        st.replyOk(id, true);
      case 'inputReaderStats':
        final ImageInput readerInput = st.inputs[m['input'] as int]!;
        st.replyOk(
          id,
          _encodeReaderStats(
            await readerInput.readerStats(reset: m['reset'] == true),
          ),
        );
      case 'viewCreate':
        final ImageInput input = st.inputs[m['input'] as int]!;
        final ImageView view = await input.createView(
          orientation: (m['orientation'] as int) == qwiOrientationApply
              ? ImageOrientationPolicy.apply
              : ImageOrientationPolicy.stored,
          cache: st.explicitCache ? st.cache : null,
          revision: m['revision'] as int,
          // An explicit cache (including the zero-byte cache of cacheBudget 0)
          // always wins over the native default internal cache, so the flag
          // is not needed here and pre-M7 libraries keep accepting flags = 0.
          useDefaultCache: true,
        );
        final int vid = st.nextView++;
        st.views[vid] = view;
        st.replyOk(id, <String, Object?>{'id': vid});
      case 'viewEstimate':
        final ImageView view = st.views[m['view'] as int]!;
        final ImageViewCost cost = await view.estimate(
          _decodeRequest(m['request'] as Map<Object?, Object?>),
        );
        st.replyOk(id, _encodeCost(cost));
      case 'viewPath':
        final ImageView view = st.views[m['view'] as int]!;
        final ImageViewPath path = await view.path(
          _decodeRequest(m['request'] as Map<Object?, Object?>),
        );
        st.replyOk(id, _encodePath(path));
      case 'viewSubmit':
        final ImageView view = st.views[m['view'] as int]!;
        final ImageViewRequest request = _decodeRequest(
          m['request'] as Map<Object?, Object?>,
        );
        final ImageJob job = st.executor.submit(
          view,
          request,
          prefetch: m['prefetch'] as bool,
        );
        st.jobs[id] = _WorkerJob(id, job, m['owned'] == true);
        st.replyOk(id, true);
      case 'jobPoll':
        final _WorkerJob? rec = st.jobs[m['job'] as int];
        if (rec != null) {
          st.replyOk(id, rec.job.poll().name);
        } else {
          st.replyOk(
            id,
            st.finishedStates[m['job'] as int] ?? ImageJobState.unknown.name,
          );
        }
      case 'jobCancel':
        final _WorkerJob? rec = st.jobs[m['job'] as int];
        if (rec != null) rec.job.cancel();
        st.replyOk(id, true);
      case 'setPrefetch':
        st.executor.setPrefetch(m['enabled'] as bool);
        st.replyOk(id, true);
      case 'setBudget':
        await st.runtime.setBudget(
          ImageBudget(
            maxSourceBytes: m['source'] as int,
            maxDecodedBytes: m['decoded'] as int,
            maxWorkingBytes: m['working'] as int,
            maxOutputBytes: m['output'] as int,
            maxCacheBytes: m['cache'] as int,
            maxLiveJobs: m['liveJobs'] as int,
          ),
        );
        st.replyOk(id, true);
      case 'setMemoryBudget':
        await st.runtime.setMemoryBudget(m['maxTotalBytes'] as int);
        st.replyOk(id, true);
      case 'memoryUsage':
        st.replyOk(id, _encodeMemoryUsage(st.runtime.memoryUsage()));
      case 'accounting':
        st.replyOk(id, _encodeAccounting(st.runtime.accounting()));
      case 'cacheStats':
        st.replyOk(id, _encodeCacheStats(st.cache.stats()));
      case 'cacheClear':
        st.cache.clear();
        st.replyOk(id, true);
      case 'cacheSetBudget':
        st.cache.setBudget(m['maxBytes'] as int);
        st.replyOk(id, true);
      case 'cacheInvalidateSource':
        st.cache.invalidateSource(m['contentTag'] as int);
        st.replyOk(id, true);
      case 'cacheInvalidateRevision':
        st.cache.invalidateRevision(m['revision'] as int);
        st.replyOk(id, true);
      case 'viewClose':
        final ImageView? view = st.views.remove(m['view'] as int);
        if (view != null) await view.close();
        st.replyOk(id, true);
      case 'close':
        await _workerClose(st, id, m['timeoutMs'] as int);
      default:
        st.replyError(id, StateError('unknown command $op'), op);
    }
  } catch (e) {
    if (op == 'close') {
      // Even if cleanup throws, the caller must get an answer.
      st.replyOk(id, <String, Object?>{'drained': false});
      Isolate.exit();
    }
    st.replyError(id, e, op);
  }
}

Future<void> _workerClose(_WorkerState st, int id, int timeoutMs) async {
  st.ticker?.cancel();
  bool drained = false;
  try {
    drained = st.runtime.shutdown(timeoutMs: timeoutMs);
  } catch (_) {
    drained = false;
  }
  // No job result message is needed: the caller already failed every
  // outstanding job with cancelled when close() started.  Release handles.
  for (final _WorkerJob rec in st.jobs.values.toList(growable: false)) {
    try {
      await rec.job.close();
    } catch (_) {}
  }
  st.jobs.clear();
  try {
    await st.executor.close();
  } catch (_) {}
  try {
    await st.cache.close();
  } catch (_) {}
  for (final ImageView v in st.views.values.toList(growable: false)) {
    try {
      await v.close();
    } catch (_) {}
  }
  st.views.clear();
  for (final ImageInput i in st.inputs.values.toList(growable: false)) {
    try {
      await i.close();
    } catch (_) {}
  }
  st.inputs.clear();
  try {
    await st.runtime.close();
  } catch (_) {}
  st.replyOk(id, <String, Object?>{'drained': drained});
  Isolate.exit();
}
