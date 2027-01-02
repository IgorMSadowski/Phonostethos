/*
 *
 * CONNECTIONS: protocol.dart owns byte encoding/decoding. main.dart owns widget state and socket callbacks. The Pi remains the server and the authority for transport/mode/gain state. A submitted command stays pending until a final CommandResult arrives.
 *
 * FUNCTIONS:
 * - main(): start the program and hand execution to the application controller or GUI framework.
 * - build(): construct Flutter widgets from the current acknowledged state.
 * - createState(): create the mutable state object for the dashboard widget.
 * - _gainLabel(): display a fractional gain code as its real multiplier.
 * - initState(): initialize the dashboard state, start its clock and connect once.
 * - Duration(): Duration.
 * - _receive(): feed received TCP chunks into the incremental frame decoder.
 * - _handleMessage(): apply a decoded server message to GUI state.
 * - _handleCommandResult(): keep pending commands pending until a final server result arrives.
 * - _updatePlots(): prepare waveform, smoothed FFT power and decaying peak traces for display.
 * - _request(): mark one GUI command pending, encode five bytes and await local socket submission; server completion still arrives later.
 * - _scheduleReconnect(): show the connection problem and schedule another asynchronous connection attempt.
 * - dispose(): cancel timers/subscriptions and close the GUI socket when the widget is removed.
 * - Column(): Column.
 * - _statusChip(): draw a compact connection status label.
 * - _buildListeningTab(): construct the Listening Tab portion of the dashboard.
 * - _chartPanel(): chart Panel.
 * - _buildControls(): construct the Controls portion of the dashboard.
 * - Text(): Text.
 * - _sendMode(): request the selected GENERAL/HEART/LUNG filter profile.
 * - _sendGain(): send the selected slider code after validating GUI readiness.
 * - _buildModeButton(): construct the Mode Button portion of the dashboard.
 * - _modeName(): return the display name for the selected filter code.
 * - _modeBand(): return the plotted frequency range for the selected mode.
 * - RangeValues(): Range Values.
 * - _bandDescription(): display the selected band-pass cutoff range.
 * - Icon(): Icon.
 * - _confirmDelete(): ask the user to confirm the selected file before submitting its deletion.
 * - Padding(): Padding.
 */

// API DOCUMENTATION FOR THIS FILE:
// Dart TCP client Socket: connect, received-byte stream and outgoing sink:
// https://api.dart.dev/dart-io/Socket-class.html
// Dart futures, streams, subscriptions and timers:
// https://api.dart.dev/dart-async/dart-async-library.html
// Dart math: sqrt/log and numeric calculations:
// https://api.dart.dev/dart-math/dart-math-library.html
// Flutter Material controls and widget APIs:
// https://api.flutter.dev/flutter/material/material-library.html
// fl_chart 0.71.0: the chart package version in pubspec.lock:
// https://pub.dev/documentation/fl_chart/0.71.0/fl_chart/
// Flutter State.setState: synchronous state update and scheduled rebuild:
// https://api.flutter.dev/flutter/widgets/State/setState.html
// Flutter showDialog: await the user confirmation result:
// https://api.flutter.dev/flutter/material/showDialog.html
// Dart IOSink.flush: asynchronous local submission, not a server acknowledgement:
// https://api.dart.dev/dart-io/IOSink/flush.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Import square-root/logarithm functions used to display spectrum amplitudes.
import 'dart:math' show sqrt;
// Import timers, stream subscriptions and asynchronous cleanup helpers.
import 'dart:async';
// Import the Dart TCP Socket client and SocketException.
import 'dart:io';

// Import waveform and FFT chart widgets and FlSpot points.
import 'package:fl_chart/fl_chart.dart';
// Import Flutter widgets, state lifecycle and the Material dashboard controls.
import 'package:flutter/material.dart';

// Import the matching command encoder, frame decoder and message records.
import 'protocol.dart';

// Start the program and hand execution to the application controller or GUI framework.
void main() => runApp(const PhonoStethosApp());

// Declare PhonoStethosApp and its related operations/state.
class PhonoStethosApp extends StatelessWidget {
  const PhonoStethosApp({super.key});

  // Implement the callback defined by the Flutter base class.
  @override
  // Set the window, panel or control title.
  // Set the debug Show Checked Mode Banner property of this widget/record.
  // Set the theme property of this widget/record.
  // Set the primary Color property of this widget/record.
  // Set the scaffold Background Color property of this widget/record.
  // Set the color Scheme property of this widget/record.
  // Set the primary property of this widget/record.
  // Set the secondary property of this widget/record.
  // Set the home property of this widget/record.
  Widget build(BuildContext context) => MaterialApp(
        title: 'PhonoStethos Dashboard',
        debugShowCheckedModeBanner: false,
        theme: ThemeData.dark().copyWith(
          primaryColor: Colors.teal,
          scaffoldBackgroundColor: const Color(0xff141414),
          colorScheme: ThemeData.dark().colorScheme.copyWith(
                primary: Colors.tealAccent,
                secondary: Colors.orangeAccent,
              ),
        ),
        home: const DashboardScreen(),
      );
}

// Declare DashboardScreen and its related operations/state.
class DashboardScreen extends StatefulWidget {
  const DashboardScreen({super.key});

  // Implement the callback defined by the Flutter base class.
  @override
  // Create the mutable state object for the dashboard widget.
  State<DashboardScreen> createState() => _DashboardScreenState();
}

// Declare _DashboardScreenState and its related operations/state.
class _DashboardScreenState extends State<DashboardScreen> {
  // Initialize host to '10.42.0.3'.
  static const _host = '10.42.0.3';
  // Initialize port to 8080.
  static const _port = 8080;

  // Incremental parser that retains incomplete TCP frame bytes between callbacks.
  final _decoder = FrameDecoder();
  // Current GUI TCP client socket; null means there is no connected socket.
  Socket? _socket;
  // The receive/error/closure callbacks registered on the current socket.
  StreamSubscription<List<int>>? _subscription;
  // One delayed reconnect attempt; null prevents assuming a retry is scheduled.
  Timer? _reconnectTimer;
  // Initialize connecting to false.
  bool _connecting = false;
  // Initialize connected to false.
  bool _connected = false;
  // Declare error Text for this operation.
  String? _errorText;
  // Command awaiting the Pi's final result; null means the GUI may submit another.
  Command? _pendingCommand;
  // Initialize mode to 0.
  int _mode = 0;
  // Initialize gain Codes to [.
  static const _gainCodes = [
    // Name this field, choice or argument: gain Half.
    gainHalf,
    // Name this field, choice or argument: gain Three Quarters.
    gainThreeQuarters,
    // Name this field, choice or argument: gain Four Fifths.
    gainFourFifths,
    1,
    2,
    3,
    4,
    5,
    6,
    7,
    8,
    9,
    10,
    11,
    12,
    13,
    14,
    15,
    16,
    17,
    18,
    19,
    20,
  ];
  // Initialize gain to 1.
  int _gain = 1;
  // Temporary slider position; it does not claim the Pi has acknowledged a new gain.
  int? _gainPreview;
  // Wire codes 101, 102 and 103 represent the fractional gain choices.
  // Display a fractional gain code as its real multiplier.
  String _gainLabel(int code) {
    // Test the condition code == gainHalf. If true, return '0.5×' to the caller.
    if (code == gainHalf) return '0.5×';
    // Test the condition code == gainThreeQuarters. If true, return '0.75×' to the caller.
    if (code == gainThreeQuarters) return '0.75×';
    // Test the condition code == gainFourFifths. If true, return '0.8×' to the caller.
    if (code == gainFourFifths) return '0.8×';
    // Return '$code×' to the caller.
    return '$code×';
  }

  // Initialize transport to Transport.live.
  Transport _transport = Transport.live;
  // Initialize waveform to const [FlSpot(0, 0)].
  List<FlSpot> _waveform = const [FlSpot(0, 0)];
  // Smoothed linear POWER values; convert their square roots to dBFS for plotting.
  List<double> _spectrumPower = [];
  // Peak trace points with an 8 dB/s decay, independent of the smoothed live trace.
  List<FlSpot> _spectrumPeaks = [];
  // Initialize spectrum Clock to Stopwatch().
  final _spectrumClock = Stopwatch();
  // Initialize last Spectrum Us to 0.
  int _lastSpectrumUs = 0;
  // Placeholder below the visible dBFS range at the first positive-frequency bin.
  List<FlSpot> _spectrum = const [FlSpot(7.8125, -120)];

  // Implement the callback defined by the Flutter base class.
  @override
  // Initialize the dashboard state, start its clock and connect once.
  void initState() {
    // Call super.initState with the arguments shown here.
    super.initState();
    // Call _spectrumClock.start with the arguments shown here.
    _spectrumClock.start();
    _connect();
  }

  // FLOWCHART: GUI events -> connect to Raspberry Pi -> receive server packets.
  Future<void> _connect() async {
    // Test the condition _connecting || _connected || !mounted. If true, leave this function; any local scoped locks are released.
    if (_connecting || _connected || !mounted) return;
    // Set connecting to true.
    _connecting = true;
    // Catch failures from the operations in this block.
    try {
      // Dart API: Socket.connect(host, port, timeout: ...).
      // Opens TCP asynchronously. await waits for the connection without freezing the UI.
      // The Pi must be listening at this address. SocketException/TimeoutException handle failure.
      // Initialize socket to await Socket.connect(.
      // Name this field, choice or argument: host.
      // Name this field, choice or argument: port.
      // Set the timeout property of this widget/record.
      final socket = await Socket.connect(_host, _port, timeout: const Duration(seconds: 3),);
      // Test the condition !mounted.
      if (!mounted) {
        // Call socket.destroy with the arguments shown here.
        socket.destroy();
        // Leave this function; any local scoped locks are released.
        return;
      }
      // Set socket to socket.
      _socket = socket;
      // Set connected to true.
      _connected = true;
      // Discard the previous contents/state of this object.
      _decoder.clear();
      // Discard the previous contents/state of this object.
      // Set pending Command to null.
      _pendingCommand = null;
      // Set error Text to null.
      _errorText = null;
      // Flutter API: setState(callback).
      // Change the widget state in the callback. Flutter then rebuilds the screen.
      // The callback must be synchronous. Network reads happen outside it.
      // Call setState with the arguments shown here.
      setState(() {});
      // Dart API: socket.listen(onData, onError: ..., onDone: ...).
      // Registers callbacks for received bytes, failure and connection closure.
      // The returned subscription is cancelled when this dashboard is disposed.
      // Set subscription to socket.listen(.
      // Name this field, choice or argument: receive.
      // Handle a TCP stream failure.
      // Call _connectionEnded with the arguments shown here.
      // Handle the TCP stream closing.
      // Stop the subscription if the stream reports an error.
      // Stream.timeout() also detects an unplugged cable when TCP does not report EOF.
      // Each received chunk resets the five-second timeout. A silent live stream
      // is treated as a lost connection and retried using the existing reconnect timer.
      _subscription = socket.timeout(const Duration(seconds: 5)).listen(
        (bytes) {
          // Ignore callbacks from an older socket after reconnecting.
          if (_socket == socket) _receive(bytes);
        },
        onError: (Object error, StackTrace stack) {
          if (_socket != socket) return;
          if (error is TimeoutException) {
            _connectionEnded('No data received from the Raspberry Pi');
          } else {
            _connectionEnded('TCP connection failed: $error');
          }
        },
        onDone: () {
          if (_socket == socket) _connectionEnded('Disconnected from the Raspberry Pi');
        },
        cancelOnError: true,
      );
    // Handle the stated exception instead of continuing with an invalid result.
    } on SocketException catch (error) {
      // Show the connection problem and schedule another asynchronous connection attempt.
      _scheduleReconnect('Cannot connect to $_host: $_port: ${error.message}');
    } on TimeoutException {
      // Show the connection problem and schedule another asynchronous connection attempt.
      _scheduleReconnect('Connection to the Raspberry Pi timed out');
    } finally {
      // Set connecting to false.
      _connecting = false;
    }
  }

  // Feed received TCP chunks into the incremental frame decoder.
  void _receive(List<int> bytes) {
    // Catch failures from the operations in this block.
    try {
      // Visit the specified items/indexes in order.
      for (final message in _decoder.add(bytes)) {
        // Apply a decoded server message to GUI state.
        _handleMessage(message);
      }
    // Handle the stated exception instead of continuing with an invalid result.
    } on FormatException catch (error) {
      _connectionEnded('Invalid server response: ${error.message}');
    }
  }

  // Apply a decoded server message to GUI state.
  void _handleMessage(ServerMessage message) {
    // Test the condition !mounted. If true, leave this function; any local scoped locks are released.
    if (!mounted) return;
    // Call setState with the arguments shown here.
    setState(() {
      // Test the condition message is StatusMessage.
      if (message is StatusMessage) {
        // Test the condition message.errorCode != 0.
        if (message.errorCode != 0) {
          // Set error Text to 'Server error ${message.errorCode}'.
          _errorText = 'Server error ${message.errorCode}';
        }

        // Leave this function; any local scoped locks are released.
        return;
      }
      // Test the condition message is StateMessage.
      if (message is StateMessage) {
        // Test the condition _transport != message.transport ||.
        if (_transport != message.transport || _mode != message.filter || _gain != message.gain) {
          // Set spectrum Power to [].
          _spectrumPower = [];
          // Set spectrum Peaks to [].
          _spectrumPeaks = [];
        }
        // Set transport to message.transport.
        _transport = message.transport;
        // Set mode to message.filter.
        _mode = message.filter;
        // Set gain to message.gain.
        _gain = message.gain;
        // Test the condition message.errorCode != 0.
        if (message.errorCode != 0) {
          // Set error Text to 'Server error ${message.errorCode}'.
          _errorText = 'Server error ${message.errorCode}';
        }

        // Leave this function; any local scoped locks are released.
        return;
      }
      // Test the condition message is DataMessage.
      if (message is DataMessage) {
        // Prepare waveform, smoothed FFT power and decaying peak traces for display.
        _updatePlots(message);

        // Leave this function; any local scoped locks are released.
        return;
      }
      // Test the condition message is CommandResultMessage.
      if (message is CommandResultMessage) {
        // Keep pending commands pending until a final server result arrives.
        _handleCommandResult(message);
        // Leave this function; any local scoped locks are released.
        return;
      }
    });
  }

  // AcceptedPending is only an acknowledgement; keep waiting for the final result.
  // Keep pending commands pending until a final server result arrives.
  void _handleCommandResult(CommandResultMessage message) {
    // Test the condition _pendingCommand != message.command.
    if (_pendingCommand != message.command) {
      // Set error Text to 'Unexpected command response'.
      _errorText = 'Unexpected command response';
      // Leave this function; any local scoped locks are released.
      return;
    }
    // Test the condition message.outcome == CommandOutcome.acceptedPending.
    if (message.outcome == CommandOutcome.acceptedPending) {
      // Leave this function; any local scoped locks are released.
      return;
    }
    // Set pending Command to null.
    _pendingCommand = null;
    // Test the condition message.outcome == CommandOutcome.rejected ||.
    if (message.outcome == CommandOutcome.rejected || message.outcome == CommandOutcome.failed) {
      _errorText =
          'Command ${message.command.name} failed (code ${message.detail})';
      // Leave this function; any local scoped locks are released.
      return;
    }
    // Set error Text to null.
    _errorText = null;
  }

  // Called inside setState after a complete Data frame has been decoded.
  // The Pi computes FFT values. These loops only prepare points for the charts.
  // Prepare waveform, smoothed FFT power and decaying peak traces for display.
  void _updatePlots(DataMessage data) {
    // Set waveform to [].
    _waveform = [];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < data.waveform.length; i++) {
      // Call _waveform.add with the arguments shown here.
      _waveform.add(FlSpot(i.toDouble(), data.waveform[i]));
    }

    // Initialize first Frame to _spectrumPower.length != data.spectrum.length.
    bool firstFrame = _spectrumPower.length != data.spectrum.length;
    // Test the condition firstFrame. If true, set spectrum power to list.filled(data.spectrum.length, 0.0).
    if (firstFrame) _spectrumPower = List.filled(data.spectrum.length, 0.0);
    // Visit the specified items/indexes in order.
    for (int i = 0; i < data.spectrum.length; i++) {
      // Initialize power to data.spectrum[i] * data.spectrum[i].
      double power = data.spectrum[i] * data.spectrum[i];
      // Test the condition firstFrame.
      if (firstFrame) {
        // Set spectrum Power[i] to power.
        _spectrumPower[i] = power;
      // Follow the alternative path when the previous condition is false.
      } else {
        // Set spectrum Power[i] to 0.35 * _spectrumPower[i] + 0.65 * power.
        _spectrumPower[i] = 0.35 * _spectrumPower[i] + 0.65 * power;
      }
    }

    // Initialize now to _spectrumClock.elapsedMicroseconds.
    int now = _spectrumClock.elapsedMicroseconds;
    // Initialize decay Db to (now - _lastSpectrumUs) * 8 / 1000000.
    double decayDb = (now - _lastSpectrumUs) * 8 / 1000000;
    // Set last Spectrum Us to now.
    _lastSpectrumUs = now;
    // Initialize visible Bins to (_modeBand(_mode).end * 1024 / 8000).floor() + 1.
    int visibleBins = (_modeBand(_mode).end * 1024 / 8000).floor() + 1;
    // Initialize previous Peaks to _spectrumPeaks.
    final previousPeaks = _spectrumPeaks;
    // Set spectrum to [].
    _spectrum = [];
    // Set spectrum Peaks to [].
    _spectrumPeaks = [];
    // Skip bin 0 (DC) only when creating the plotted frequency points.
    for (int i = 1; i < visibleBins; i++) {
      // Convert the original FFT bin index to its frequency in Hz.
      double frequency = i * 8000 / 1024;
      // Convert the received magnitude to dBFS.
      double peakDb = spectrumDbfs(data.spectrum[i]);
      // The first plotted point is bin 1, so its list index is 0.
      if (i - 1 < previousPeaks.length) {
        // Apply decay to the previous peak at the same frequency.
        double previousDb = previousPeaks[i - 1].y - decayDb;
        // Test the condition previousDb > peakDb. If true, set peak db to previousdb.
        if (previousDb > peakDb) peakDb = previousDb;
      }
      // Call _spectrumPeaks.add with the arguments shown here.
      _spectrumPeaks.add(FlSpot(frequency, peakDb));
      // Initialize live Db to spectrumDbfs(sqrt(_spectrumPower[i])).
      double liveDb = spectrumDbfs(sqrt(_spectrumPower[i]));
      // Call _spectrum.add with the arguments shown here.
      _spectrum.add(FlSpot(frequency, liveDb));
    }
  }

  // The GUI sends a request. The Pi validates it and returns CommandResult/State.
  // One pending command prevents conflicting button presses while workers finish.
  // FLOWCHART: GUI send command -> mark pending -> send five bytes.
  // Mark one GUI command pending, encode five bytes and submit them to the socket.
  Future<void> _request(Command command, int value) async {
    // Test the condition !_connected || _pendingCommand != null. If true, leave this function; any local scoped locks are released.
    if (!_connected || _pendingCommand != null) return;
    // Initialize socket to _socket.
    final socket = _socket;
    // Test the condition socket == null. If true, leave this function; any local scoped locks are released.
    if (socket == null) return;
    // Catch failures from the operations in this block.
    try {
      // Set pending Command to command.
      _pendingCommand = command;
      // Dart API: Socket.add(bytes) queues bytes for TCP transmission.
      // Socket.flush() requests delivery of buffered bytes and returns a Future.
      // The server CommandResult, rather than this call, confirms the requested operation.
      // Test the condition mounted. If true, call setstate with the arguments shown here.
      if (mounted) setState(() {});
      // Call socket.add with the arguments shown here.
      socket.add(encodeCommand(command, value));
      // Wait for local socket submission so asynchronous send errors reach this try/catch.
      await socket.flush().timeout(const Duration(seconds: 5));
    } on TimeoutException {
      // The old send may finish after a new socket has already connected.
      if (_socket == socket) _connectionEnded('Command transmission timed out');
    } on SocketException catch (error) {
      if (_socket == socket) _connectionEnded('Failed to send command: ${error.message}');
    } on StateError catch (error) {
      if (_socket == socket) _connectionEnded('Cannot submit command: $error');
    }
  }

  void _connectionEnded(String reason) {
    // Test the condition !_connected && _reconnectTimer != null. If true, leave this function; any local scoped locks are released.
    if (!_connected && _reconnectTimer != null) return;
    // Set connected to false.
    _connected = false;
    // Discard pending commands and stale graph data from the lost connection.
    _pendingCommand = null;
    _gainPreview = null;
    _waveform = const [FlSpot(0, 0)];
    _spectrum = const [FlSpot(7.8125, -120)];
    _spectrumPower = [];
    _spectrumPeaks = [];
    _socket?.destroy();
    // Set socket to null.
    _socket = null;
    // Call unawaited with the arguments shown here.
    unawaited(_subscription?.cancel());
    // Set subscription to null.
    _subscription = null;
    // Show the connection problem and schedule another asynchronous connection attempt.
    _scheduleReconnect(reason);
  }

  // Show the connection problem and schedule another asynchronous connection attempt.
  void _scheduleReconnect(String reason) {
    // Test the condition !mounted. If true, leave this function; any local scoped locks are released.
    if (!mounted) return;
    // Call setState with the arguments shown here.
    setState(() {
      // Set error Text to reason.
      _errorText = reason;
    });
    // A retry is already scheduled; do not create a second timer.
    if (_reconnectTimer != null) return;
    // Set reconnect Timer to Timer(const Duration(seconds: 3), () {.
    _reconnectTimer = Timer(const Duration(seconds: 3), () {
      // Set reconnect Timer to null.
      _reconnectTimer = null;
      _connect();
    });
  }

  // Implement the callback defined by the Flutter base class.
  @override
  // Cancel timers/subscriptions and close the GUI socket when the widget is removed.
  void dispose() {
    _reconnectTimer?.cancel();
    // Call unawaited with the arguments shown here.
    unawaited(_subscription?.cancel());
    _socket?.destroy();
    // Call super.dispose with the arguments shown here.
    super.dispose();
  }

  // Implement the callback defined by the Flutter base class.
  @override
  // Construct Flutter widgets from the current acknowledged state.
  Widget build(BuildContext context) {
    // Return DefaultTabController( to the caller.
    // Set the length property of this widget/record.
    // Place this widget inside its parent.
    // Set the app Bar property of this widget/record.
    // Set the window, panel or control title.
    // Choose this element's background color.
    // Set the actions property of this widget/record.
    // Call _statusChip with the arguments shown here.
    // Call _statusChip with the arguments shown here.
    // Set the bottom property of this widget/record.
    // Set the indicator Color property of this widget/record.
    // Set the label Color property of this widget/record.
    // Set the unselected Label Color property of this widget/record.
    // Set the tabs property of this widget/record.
    // Set the icon property of this widget/record.
    // Display this label.
    // Call Tab with the arguments shown here.
    // Set the icon property of this widget/record.
    // Display this label.
    // Set the on Tap property of this widget/record.
    // Set the body property of this widget/record.
    // Place these child widgets in the order listed.
    // Test the condition _errorText != null.
    // Call MaterialBanner with the arguments shown here.
    // Set the content property of this widget/record.
    // Set the leading property of this widget/record.
    // Set the actions property of this widget/record.
    // Call TextButton with the arguments shown here.
    // Enable this button with the callback below; null disables it.
    // Place this widget inside its parent.
    // Call Expanded with the arguments shown here.
    // Place this widget inside its parent.
    // Place these child widgets in the order listed.
    return Scaffold(
      appBar: AppBar(
        title: const Text('PhonoStethos Live Clinical Dashboard'),
        backgroundColor: Colors.black45,
        actions: [
          _statusChip(_connected ? 'USB-C Link Active' : 'USB-C Disconnected',
              _connected ? Colors.green.shade800 : Colors.red.shade800),
        ],
      ),
      body: Column(children: [
        if (_errorText != null)
          MaterialBanner(content: Text(_errorText!), actions: [
            TextButton(onPressed: () => setState(() => _errorText = null), child: const Text('DISMISS')),
          ]),
        Expanded(child: _buildListeningTab()),
      ]),
    );
  }

  // Leave this spacing around the child widget.
  // Place this widget inside its parent.
  // Set the visual Density property of this widget/record.
  // Set the label property of this widget/record.
  // Set the side property of this widget/record.
  // Choose this element's background color.
  Widget _statusChip(String label, Color color) => Padding(
        padding: const EdgeInsets.symmetric(vertical: 8),
        child: Chip(
          visualDensity: VisualDensity.compact,
          label: Text(label),
          side: BorderSide(color: color.withValues(alpha: 0.6)),
          backgroundColor: color.withValues(alpha: 0.12),
        ),
      );

  // Build this widget when the framework requests it.
  Widget _buildListeningTab() => LayoutBuilder(
        builder: (context, constraints) {
          // Initialize narrow to constraints.maxWidth < 850.
          final narrow = constraints.maxWidth < 850;
          // Initialize charts to Column(.
          // Place these child widgets in the order listed.
          // Call Expanded with the arguments shown here.
          // Place this widget inside its parent.
          // Name this field, choice or argument: waveform.
          // Set the min Y property of this widget/record.
          // Set the max Y property of this widget/record.
          // Set the max X property of this widget/record.
          // Call Expanded with the arguments shown here.
          // Place this widget inside its parent.
          // Name this field, choice or argument: spectrum.
          // Set the min Y property of this widget/record.
          // Set the max Y property of this widget/record.
          // Set the max X property of this widget/record.
          // Peak trace points with an 8 dB/s decay, independent of the smoothed live trace.
          // Set the highlighted Range property of this widget/record.
          // Set the frequency Axis property of this widget/record.
          final charts = Column(
            children: [
              Expanded(
                child: _chartPanel(
                  'Processed waveform',
                  '128 ms history · normalized PCM16',
                  _waveform,
                  Colors.tealAccent,
                  minY: -1,
                  maxY: 1,
                  maxX: 1024,
                ),
              ),
              const SizedBox(height: 12),
              Expanded(
                child: _chartPanel(
                  'Frequency spectrum · ${_modeName(_mode)}',
                  '${_bandDescription(_mode)} · orange: live · cyan: recent peaks',
                  _spectrum,
                  Colors.orangeAccent,
                  minY: -90,
                  maxY: 0,
                  maxX: _modeBand(_mode).end,
                  peakSpots: _spectrumPeaks,
                  highlightedRange: _modeBand(_mode),
                  frequencyAxis: true,
                ),
              ),
            ],
          );
          // Initialize controls to _buildControls().
          final controls = _buildControls();
          // Return Padding( to the caller.
          // Leave this spacing around the child widget.
          // Place this widget inside its parent.
          // Place these child widgets in the order listed.
          // Call SizedBox with the arguments shown here.
          // Name this field, choice or argument: controls.
          // Place these child widgets in the order listed.
          // Call Expanded with the arguments shown here.
          // Call SizedBox with the arguments shown here.
          return Padding(
            padding: const EdgeInsets.all(16),
            child: narrow
                ? ListView(
                    children: [
                      SizedBox(height: 560, child: charts),
                      const SizedBox(height: 16),
                      controls,
                    ],
                  )
                : Row(
                    children: [
                      Expanded(flex: 3, child: charts),
                      const SizedBox(width: 16),
                      SizedBox(width: 340, child: controls),
                    ],
                  ),
          );
        },
      );

  // Place this widget inside its parent.
  // Leave this spacing around the child widget.
  // Place these child widgets in the order listed.
  // Call Text with the arguments shown here.
  // Set the style property of this widget/record.
  // Call _buildModeButton with the arguments shown here.
  // Call _buildModeButton with the arguments shown here.
  // Call _buildModeButton with the arguments shown here.
  // Call Row with the arguments shown here.
  // Place these child widgets in the order listed.
  // Call Text with the arguments shown here.
  // Call Slider with the arguments shown here.
  // Display the current acknowledged or preview value.
  // Set the maximum displayed control/chart value.
  // Choose the number of selectable slider intervals.
  // Set the label property of this widget/record.
  // Handle a user changing this control.
  // Call setState with the arguments shown here.
  // Declare null for this operation.
  // Send the selected value after the user releases the slider.
  // Declare null for this operation.
  // Call FilledButton.icon with the arguments shown here.
  // Enable this button with the callback below; null disables it.
  // Set the icon property of this widget/record.
  // Set the label property of this widget/record.
  // Call OutlinedButton.icon with the arguments shown here.
  // Enable this button with the callback below; null disables it.
  // Declare null for this operation.
  // Set the icon property of this widget/record.
  // Set the label property of this widget/record.
  // Call OutlinedButton.icon with the arguments shown here.
  // Enable this button with the callback below; null disables it.
  // Declare null for this operation.
  // Set the icon property of this widget/record.
  // Set the label property of this widget/record.
  Widget _buildControls() => Card(
        child: ListView(
          padding: const EdgeInsets.all(20),
          children: [
            Text('Transport: ${_transport.name.toUpperCase()}'),
            const SizedBox(height: 16),
            const Text('DSP Filter Mode', style: TextStyle(fontSize: 16, fontWeight: FontWeight.bold),),
            const SizedBox(height: 12),
            _buildModeButton(0, 'General (20 - 2000 Hz)', Colors.blue),
            _buildModeButton(1, 'Heart Murmurs (20 - 600 Hz)', Colors.red),
            _buildModeButton(2, 'Lung Sounds (100 - 1000 Hz)', Colors.amber),
            const SizedBox(height: 8),
            const Divider(),
            Row(
              children: [
                const Expanded(child: Text('Gain (live and playback)')),
                Text(_gainLabel(_gainPreview ?? _gain)),
              ],
            ),
            Slider(
              value: _gainCodes
                  .indexOf(_gainPreview ?? _gain)
                  .clamp(0, _gainCodes.length - 1)
                  .toDouble(),
              max: (_gainCodes.length - 1).toDouble(),
              divisions: _gainCodes.length - 1,
              label: _gainLabel(_gainPreview ?? _gain),
              onChanged: _enabled
                  ? (value) =>
                      setState(() => _gainPreview = _gainCodes[value.round()])
                  : null,
              onChangeEnd: _enabled
                  ? (value) {
                      // Call setState with the arguments shown here.
                      setState(() => _gainPreview = null);
                      // Call _sendGain with the arguments shown here.
                      _sendGain(_gainCodes[value.round()]);
                    }
                  : null,
            ),
            const Text('Live Audio Capture'),
          ],
        ),
      );

  // Complete this expression or declaration.
  bool get _enabled => _connected && _pendingCommand == null;

  void _sendMode(int value) {
    // Call setState with the arguments shown here.
    setState(() => _mode = value);
    // Mark one GUI command pending, encode five bytes and submit them to the socket.
    _request(Command.setMode, value);
  }

  void _sendGain(int value) {
    // Mark one GUI command pending, encode five bytes and submit them to the socket.
    _request(Command.setGain, value);
  }

  // Leave this spacing around the child widget.
  // Place this widget inside its parent.
  // Set the style property of this widget/record.
  // Choose this element's background color.
  // Set the foreground Color property of this widget/record.
  // Set the minimum Size property of this widget/record.
  // Enable this button with the callback below; null disables it.
  // Place this widget inside its parent.
  Widget _buildModeButton(int mode, String label, Color activeColor) => Padding(
        padding: const EdgeInsets.only(bottom: 8),
        child: ElevatedButton(
          style: ElevatedButton.styleFrom(
            backgroundColor: _mode == mode ? activeColor : Colors.grey.shade900,
            foregroundColor: Colors.white,
            minimumSize: const Size.fromHeight(42),
          ),
          onPressed: _enabled ? () => _sendMode(mode) : null,
          child: Text(label, style: const TextStyle(fontSize: 14)),
        ),
      );

  String _modeName(int mode) =>
      // Complete this expression or declaration.
      const ['General', 'Heart', 'Lung'][mode.clamp(0, 2)];

  RangeValues _modeBand(int mode) {
    // Choose one branch from the supplied command/state value.
    switch (mode) {
      // Handle the 1 choice in this switch.
      case 1:
        // Return const RangeValues(20, 600) to the caller.
        return const RangeValues(20, 600);
      // Handle the 2 choice in this switch.
      case 2:
        // Return const RangeValues(100, 1000) to the caller.
        return const RangeValues(100, 1000);
      // Handle values not matched by an earlier case.
      default:
        // Return const RangeValues(20, 2000) to the caller.
        return const RangeValues(20, 2000);
    }
  }

  String _bandDescription(int mode) {
    // Initialize band to _modeBand(mode).
    final band = _modeBand(mode);
    // Return '${band.start.round()}–${band.end.round()} Hz passband' to the caller.
    return '${band.start.round()}–${band.end.round()} Hz passband';
  }

  // Leave this spacing around the child widget.
  // Place this widget inside its parent.
  // Set the cross Axis Alignment property of this widget/record.
  // Place these child widgets in the order listed.
  // Call Row with the arguments shown here.
  // Place these child widgets in the order listed.
  // Call Text with the arguments shown here.
  // Set the style property of this widget/record.
  // Set the dimension property of this widget/record.
  // Place this widget inside its parent.
  // Call IconButton with the arguments shown here.
  // Set the tooltip property of this widget/record.
  // Enable this button with the callback below; null disables it.
  // Set the icon property of this widget/record.
  // Call Expanded with the arguments shown here.
  // Place this widget inside its parent.
  // Set the item Count property of this widget/record.
  // Set the separator Builder property of this widget/record.
  // Set the item Builder property of this widget/record.
  // Declare title for this operation.
  // Declare subtitle for this operation.
  // Declare spots for this operation.
  // Declare color for this operation.
  Widget _chartPanel(
    String title,
    String subtitle,
    List<FlSpot> spots,
    Color color, {
    required double minY,
    required double maxY,
    required double maxX,
    // Declare highlighted Range for this operation.
    RangeValues? highlightedRange,
    // Initialize frequency Axis to false.
    bool frequencyAxis = false,
    // Initialize peak Spots to const [].
    List<FlSpot> peakSpots = const [],
  }) =>
      // Call Card with the arguments shown here.
      // Place this widget inside its parent.
      // Leave this spacing around the child widget.
      // Place this widget inside its parent.
      // Set the cross Axis Alignment property of this widget/record.
      // Place these child widgets in the order listed.
      // Call Text with the arguments shown here.
      // Call Text with the arguments shown here.
      // Call Expanded with the arguments shown here.
      // Place this widget inside its parent.
      // Call LineChartData with the arguments shown here.
      // Set the min X property of this widget/record.
      // Set the max X property of this widget/record.
      // Set the min Y property of this widget/record.
      // Set the max Y property of this widget/record.
      // Set the grid Data property of this widget/record.
      // Set the border Data property of this widget/record.
      // Set the titles Data property of this widget/record.
      // Set the top Titles property of this widget/record.
      // Set the side Titles property of this widget/record.
      // Set the right Titles property of this widget/record.
      // Set the side Titles property of this widget/record.
      // Set the bottom Titles property of this widget/record.
      // Set the axis Name Widget property of this widget/record.
      // Set the side Titles property of this widget/record.
      // Set the show Titles property of this widget/record.
      // Set the interval property of this widget/record.
      // Set the reserved Size property of this widget/record.
      // Set the get Titles Widget property of this widget/record.
      // Set the meta property of this widget/record.
      // Place this widget inside its parent.
      // Call value.round with the arguments shown here.
      // Set the style property of this widget/record.
      // Choose this element's display color.
      // Set the font Size property of this widget/record.
      // Set the left Titles property of this widget/record.
      // Set the axis Name Widget property of this widget/record.
      // Set the side Titles property of this widget/record.
      // Set the show Titles property of this widget/record.
      // Set the interval property of this widget/record.
      // Set the reserved Size property of this widget/record.
      // Set the get Titles Widget property of this widget/record.
      // Set the meta property of this widget/record.
      // Place this widget inside its parent.
      // Call value.round with the arguments shown here.
      // Set the style property of this widget/record.
      // Choose this element's display color.
      // Set the font Size property of this widget/record.
      // Set the line Touch Data property of this widget/record.
      // Set the range Annotations property of this widget/record.
      // Call VerticalRangeAnnotation with the arguments shown here.
      // Set the x1 property of this widget/record.
      // Set the x2 property of this widget/record.
      // Choose this element's display color.
      // Supply the plotted waveform/spectrum series.
      // Test the condition peakSpots.isNotEmpty.
      // Call LineChartBarData with the arguments shown here.
      // Supply the x/y sample points for this trace.
      // Choose this element's display color.
      // Set the bar Width property of this widget/record.
      // Set the dot Data property of this widget/record.
      // Call LineChartBarData with the arguments shown here.
      // Supply the x/y sample points for this trace.
      // Choose this element's display color.
      // Set the bar Width property of this widget/record.
      // Set the dot Data property of this widget/record.
      // Set the is Curved property of this widget/record.
      // Set the duration property of this widget/record.
      Card(
        child: Padding(
          padding: const EdgeInsets.fromLTRB(16, 12, 16, 8),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(title, style: Theme.of(context).textTheme.titleMedium),
              Text(subtitle, style: Theme.of(context).textTheme.bodySmall),
              const SizedBox(height: 8),
              Expanded(
// fl_chart API: LineChart(LineChartData(...)).
// Draws the series of FlSpot(frequencyHz, dBFS) points with explicit axis bounds.
// The chart consumes values computed above and does not perform the FFT.
                child: LineChart(
                  LineChartData(
                    minX: 0,
                    maxX: maxX,
                    minY: minY,
                    maxY: maxY,
                    gridData:
                        const FlGridData(show: true, drawVerticalLine: false),
                    borderData: FlBorderData(show: false),
                    titlesData: const FlTitlesData(
                      topTitles: AxisTitles(sideTitles: SideTitles(showTitles: false),),
                      rightTitles: AxisTitles(sideTitles: SideTitles(showTitles: false),),
                    ).copyWith(
                      bottomTitles: AxisTitles(
                        axisNameWidget:
                            frequencyAxis ? const Text('Frequency (Hz)') : null,
                        sideTitles: SideTitles(
                          showTitles: frequencyAxis,
                          interval: maxX <= 600 ? 100 : maxX / 4,
                          reservedSize: 28,
                          getTitlesWidget: (value, meta) => SideTitleWidget(
                            meta: meta,
                            child: Text(
                              value.round().toString(),
                              style: const TextStyle(color: Colors.white70, fontSize: 9,),
                            ),
                          ),
                        ),
                      ),
                      leftTitles: AxisTitles(
                        axisNameWidget:
                            frequencyAxis ? const Text('dBFS') : null,
                        sideTitles: SideTitles(
                          showTitles: frequencyAxis,
                          interval: 30,
                          reservedSize: 36,
                          getTitlesWidget: (value, meta) => SideTitleWidget(
                            meta: meta,
                            child: Text(
                              value.round().toString(),
                              style: const TextStyle(color: Colors.white70, fontSize: 9,),
                            ),
                          ),
                        ),
                      ),
                    ),
                    lineTouchData: const LineTouchData(enabled: false),
                    rangeAnnotations: RangeAnnotations(
                      verticalRangeAnnotations: highlightedRange == null
                          ? const []
                          : [
                              VerticalRangeAnnotation(
                                x1: highlightedRange.start,
                                x2: highlightedRange.end,
                                color:
                                    Colors.tealAccent.withValues(alpha: 0.10),
                              ),
                            ],
                    ),
                    lineBarsData: [
                      if (peakSpots.isNotEmpty)
                        LineChartBarData(
                          spots: peakSpots,
                          color: Colors.cyanAccent.withValues(alpha: 0.7),
                          barWidth: 1,
                          dotData: const FlDotData(show: false),
                        ),
                      LineChartBarData(
                        spots: spots,
                        color: color,
                        barWidth: 1.5,
                        dotData: const FlDotData(show: false),
                        isCurved: false,
                      ),
                    ],
                  ),
                  duration: Duration.zero,
                ),
              ),
            ],
          ),
        ),
      );
}
