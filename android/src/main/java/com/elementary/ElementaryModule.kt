package com.elementary

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Log
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.bridge.ReactContextBaseJavaModule
import com.facebook.react.bridge.ReactMethod
import com.facebook.react.bridge.Promise
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.LifecycleEventListener
import com.facebook.react.bridge.WritableMap
import com.facebook.react.modules.core.DeviceEventManagerModule

data class AudioResourceInfo(
  val success: Boolean,
  val error: String,
  val key: String,
  val channels: Int,
  val sampleCount: Long,
  val sampleRate: Int,
  val durationMs: Double
)

class ElementaryModule(reactContext: ReactApplicationContext) :
  ReactContextBaseJavaModule(reactContext), LifecycleEventListener {

  private val audioManager = reactContext.getSystemService(Context.AUDIO_SERVICE) as AudioManager
  private var audioFocusRequest: AudioFocusRequest? = null
  private var hasAudioFocus = false
  private var sessionEnabled = true
  private var playbackRequested = false
  private var hostPaused = false
  private var eventPollHandler: Handler? = null
  private var eventPollRunnable: Runnable? = null
  private var eventPollIntervalMs: Long = 33 // Default ~30Hz
  private var listenerCount: Int = 0
  private var hasEventListeners: Boolean = false

  private val audioFocusChangeListener = AudioManager.OnAudioFocusChangeListener { focusChange ->
    when (focusChange) {
      AudioManager.AUDIOFOCUS_GAIN -> {
        if (!playbackRequested || hostPaused || !sessionEnabled) return@OnAudioFocusChangeListener
        Log.d(TAG, "Audio focus gained, restarting device")
        hasAudioFocus = true
        nativeStartDevice()
      }
      AudioManager.AUDIOFOCUS_LOSS -> {
        Log.d(TAG, "Audio focus lost permanently, stopping device")
        hasAudioFocus = false
        nativeStopDevice()
      }
      AudioManager.AUDIOFOCUS_LOSS_TRANSIENT -> {
        Log.d(TAG, "Audio focus lost transiently, stopping device")
        hasAudioFocus = false
        nativeStopDevice()
      }
      AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK -> {
        Log.d(TAG, "Audio focus lost (duck), stopping device")
        hasAudioFocus = false
        nativeStopDevice()
      }
    }
  }

  private val noisyAudioReceiver = object : BroadcastReceiver() {
    override fun onReceive(context: Context?, intent: Intent?) {
      if (intent?.action == AudioManager.ACTION_AUDIO_BECOMING_NOISY) {
        Log.d(TAG, "Audio becoming noisy (headphones disconnected), restarting device")
        nativeStopDevice()
        if (sessionEnabled && !hostPaused && hasAudioFocus) nativeStartDevice()
      }
    }
  }

  override fun getName(): String {
    return NAME
  }

  @ReactMethod
  fun getSampleRate(promise: Promise) {
    promise.resolve(nativeGetSampleRate())
  }

  @ReactMethod
  fun applyInstructions(message: String) {
    nativeApplyInstructions(message)
    reactApplicationContext.runOnUiQueueThread {
      if (!playbackRequested && sessionEnabled) {
        playbackRequested = true
        resumePlayback()
      }
    }
  }

  @ReactMethod
  fun activateAudioSession(promise: Promise) {
    reactApplicationContext.runOnUiQueueThread {
      if (hostPaused) {
        promise.resolve(false)
        return@runOnUiQueueThread
      }
      sessionEnabled = true
      playbackRequested = true
      resumePlayback()
      promise.resolve(hasAudioFocus && nativeIsDeviceRunning())
    }
  }

  @ReactMethod
  fun deactivateAudioSession(promise: Promise) {
    reactApplicationContext.runOnUiQueueThread {
      sessionEnabled = false
      nativeStopDevice()
      abandonAudioFocus()
      promise.resolve(true)
    }
  }

  @ReactMethod
  fun configureAudioSession(category: String, mode: String, options: com.facebook.react.bridge.ReadableArray, promise: Promise) {
    // Only iOS has AVAudioSession. Leave Android audio focus alone.
    promise.resolve(null)
  }

  @ReactMethod
  fun disableAudioSessionManagement() {
    // iOS-only API. Android keeps its existing audio focus behavior.
  }

  @ReactMethod
  fun addListener(eventName: String) {
    listenerCount++
    hasEventListeners = true
  }

  @ReactMethod
  fun removeListeners(count: Double) {
    listenerCount -= count.toInt()
    if (listenerCount <= 0) {
      listenerCount = 0
      hasEventListeners = false
    }
  }

  /**
   * Start polling for runtime events (el.snapshot, el.meter, el.scope, el.fft).
   * Polling interval defaults to 33ms (~30Hz) — use configureEventPolling to change.
   * Call stopEventPolling to halt polling and release native timer resources.
   */
  @ReactMethod
  fun startEventPolling(promise: Promise) {
    if (eventPollHandler != null) {
      promise.resolve(true) // Already running
      return
    }
    startEventPolling()
    promise.resolve(true)
  }

  /**
   * Stop polling for runtime events. Call startEventPolling to resume.
   */
  @ReactMethod
  fun stopEventPolling(promise: Promise) {
    stopEventPolling()
    promise.resolve(true)
  }

  /**
   * Configure the event polling interval in milliseconds.
   * Must be called before startEventPolling, or polling will be restarted
   * with the new interval.
   *
   * Typical values:
   *   - 33ms (~30Hz): smooth metering and playhead updates
   *   - 100ms (~10Hz): drift correction only, minimal JS thread overhead
   *
   * No-op if polling is not needed (consumers that don't use el.snapshot
   * or el.meter can skip polling entirely by not calling startEventPolling).
   */
  @ReactMethod
  fun configureEventPolling(intervalMs: Double, promise: Promise) {
    eventPollIntervalMs = intervalMs.toLong().coerceIn(10, 1000)
    // If already running, restart with new interval
    if (eventPollHandler != null) {
      stopEventPolling()
      startEventPolling()
    }
    promise.resolve(true)
  }

  @ReactMethod
  fun loadAudioResource(key: String, filePath: String, promise: Promise) {
    loadResource(key, filePath, false, promise)
  }

  @ReactMethod
  fun loadAudioResourceForReadback(key: String, filePath: String, promise: Promise) {
    loadResource(key, filePath, true, promise)
  }

  private fun loadResource(key: String, filePath: String, readback: Boolean, promise: Promise) {
    Thread {
      try {
        val result = nativeLoadAudioResource(key, filePath, readback)
        if (result == null) {
          promise.reject("E_NATIVE_ERROR", "Native audio engine not initialized")
          return@Thread
        }

        if (!result.success) {
          promise.reject("E_LOAD_FAILED", result.error)
          return@Thread
        }

        val info = Arguments.createMap().apply {
          putString("key", result.key)
          putInt("channels", result.channels)
          putDouble("sampleCount", result.sampleCount.toDouble())
          putInt("sampleRate", result.sampleRate)
          putDouble("durationMs", result.durationMs)
        }
        promise.resolve(info)
      } catch (e: Exception) {
        promise.reject("E_LOAD_FAILED", e.message, e)
      }
    }.start()
  }

  @ReactMethod
  fun readAudioResourcePCM(key: String, startFrame: Double, frameCount: Double, promise: Promise) {
    Thread {
      try {
        val pcm = nativeReadAudioResourcePCM(key, startFrame, frameCount)
          ?: throw IllegalStateException("Native audio engine not initialized")
        val samples = Arguments.createArray()
        pcm.forEach { samples.pushDouble(it.toDouble()) }
        promise.resolve(samples)
      } catch (e: Exception) {
        promise.reject("E_PCM_READ", e.message, e)
      }
    }.start()
  }

  @ReactMethod
  fun unloadAudioResource(key: String, promise: Promise) {
    try {
      val result = nativeUnloadAudioResource(key)
      promise.resolve(result)
    } catch (e: Exception) {
      promise.reject("E_UNLOAD_FAILED", e.message, e)
    }
  }

  @ReactMethod
  fun getDocumentsDirectory(promise: Promise) {
    val documentsDir = reactApplicationContext.filesDir.absolutePath
    promise.resolve(documentsDir)
  }

  @ReactMethod
  fun getBundlePath(promise: Promise) {
    val dataDir = reactApplicationContext.applicationInfo.dataDir
    promise.resolve(dataDir)
  }

  @ReactMethod
  fun setProperty(nodeHash: Double, key: String, value: Double) {
    // Native integrations apply renderer instruction batches via Runtime::applyInstructions:
    // https://www.elementary.audio/docs/guides/Native_Integrations#applyinstructions
    // The SET_PROPERTY opcode (3) comes from Elementary's Runtime.h.
    val instruction = "[3,${nodeHash.toLong()},${org.json.JSONObject.quote(key)},$value]"
    val batch = "[$instruction]"
    nativeApplyInstructions(batch)
  }

  @ReactMethod
  fun getAudioInfo(promise: Promise) {
    val info = Arguments.createMap().apply {
      putInt("channels", nativeGetNumChannels())
      putInt("sampleRate", nativeGetSampleRate())
      putBoolean("engineRunning", nativeIsDeviceRunning())
      putBoolean("runtimeReady", nativeGetSampleRate() > 0)
    }
    promise.resolve(info)
  }

  private fun sendEvent(eventName: String, params: WritableMap?) {
    reactApplicationContext
      .getJSModule(DeviceEventManagerModule.RCTDeviceEventEmitter::class.java)
      .emit(eventName, params)
  }

  fun emitAudioPlaybackFinished() {
    sendEvent("AudioPlaybackFinished", null)
  }

  private fun requestAudioFocus() {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
      val focusRequest = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
        .setAudioAttributes(
          AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
            .build()
        )
        .setOnAudioFocusChangeListener(audioFocusChangeListener)
        .build()
      audioFocusRequest = focusRequest
      val result = audioManager.requestAudioFocus(focusRequest)
      hasAudioFocus = result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED
    } else {
      @Suppress("DEPRECATION")
      val result = audioManager.requestAudioFocus(
        audioFocusChangeListener,
        AudioManager.STREAM_MUSIC,
        AudioManager.AUDIOFOCUS_GAIN
      )
      hasAudioFocus = result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED
    }
    Log.d(TAG, "Audio focus requested, granted: $hasAudioFocus")
  }

  private fun abandonAudioFocus() {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
      audioFocusRequest?.let { audioManager.abandonAudioFocusRequest(it) }
    } else {
      @Suppress("DEPRECATION")
      audioManager.abandonAudioFocus(audioFocusChangeListener)
    }
    hasAudioFocus = false
  }

  override fun onHostResume() {
    hostPaused = false
    resumePlayback()
  }

  private fun resumePlayback() {
    if (!playbackRequested || hostPaused || !sessionEnabled) return
    if (!hasAudioFocus) {
      Log.d(TAG, "Host resumed without audio focus, re-requesting")
      requestAudioFocus()
    }
    if (hasAudioFocus && !nativeIsDeviceRunning()) {
      Log.d(TAG, "Device not running, restarting")
      nativeStartDevice()
      Log.d(TAG, "Device running after start: ${nativeIsDeviceRunning()}")
    }
  }

  override fun onHostPause() {
    nativeStopDevice()
    hostPaused = true
    abandonAudioFocus()
  }

  override fun onHostDestroy() {
    stopEventPolling()
    abandonAudioFocus()
    try {
      reactApplicationContext.unregisterReceiver(noisyAudioReceiver)
    } catch (_: IllegalArgumentException) {
      // Receiver was not registered
    }
  }

  // Event polling: drain el.snapshot / el.meter / el.scope events from
  // the Elementary C++ runtime and forward to JS.
  // Mirrors the iOS dispatch_source_t timer in Elementary.mm.
  private fun startEventPolling() {
    if (eventPollHandler != null) return // Already running

    eventPollHandler = Handler(Looper.getMainLooper())
    eventPollRunnable = object : Runnable {
      override fun run() {
        if (!reactApplicationContext.hasActiveCatalystInstance()) return
        if (!hasEventListeners) {
          // No JS listeners — skip polling to avoid unnecessary work.
          // Re-check next tick in case a listener is added.
          eventPollHandler?.postDelayed(this, eventPollIntervalMs)
          return
        }
        try {
          val eventsJson = nativeProcessQueuedEvents()
          // Format: [{"type":"snapshot","source":"playhead","data":1.25}, ...]
          if (eventsJson.length > 2) { // Skip "[]"
            try {
              val arr = org.json.JSONArray(eventsJson)
              for (i in 0 until arr.length()) {
                val obj = arr.getJSONObject(i)
                val params = Arguments.createMap().apply {
                  val keys = obj.keys()
                  while (keys.hasNext()) {
                    val key = keys.next()
                    val value = obj.get(key)
                    when (value) {
                      is String -> putString(key, value)
                      is Int -> putInt(key, value)
                      is Double -> putDouble(key, value)
                      is Boolean -> putBoolean(key, value)
                      is Long -> putDouble(key, value.toDouble())
                      else -> putString(key, value.toString())
                    }
                  }
                }
                sendEvent("elementaryEvent", params)
              }
            } catch (e: Exception) {
              Log.d(TAG, "Event parse error: ${e.message}")
            }
          }
        } catch (e: Exception) {
          Log.d(TAG, "Event polling error: ${e.message}")
        }
        eventPollHandler?.postDelayed(this, eventPollIntervalMs)
      }
    }
    eventPollHandler?.post(eventPollRunnable!!)
    Log.d(TAG, "Event polling started at ~${1000.0 / eventPollIntervalMs}Hz (${eventPollIntervalMs}ms interval)")
  }

  private fun stopEventPolling() {
    eventPollRunnable?.let { eventPollHandler?.removeCallbacks(it) }
    eventPollHandler = null
    eventPollRunnable = null
    Log.d(TAG, "Event polling stopped")
  }

  companion object {
    const val NAME = "Elementary"
    private const val TAG = "Elementary"
  }

  init {
    System.loadLibrary("react-native-elementary")
    // Create the runtime for preloads, but don't claim focus or start audio
    // until the first graph or an explicit activation.
    nativeStartAudioEngine()

    val filter = IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY)
    reactContext.registerReceiver(noisyAudioReceiver, filter)

    reactContext.addLifecycleEventListener(this)

    // Event polling is NOT started automatically.
    // Consumers that need el.snapshot / el.meter / el.scope events must
    // explicitly call startEventPolling() (or configureEventPolling +
    // startEventPolling) to opt in. This avoids unnecessary JS thread
    // overhead for apps that only use setProperty for real-time updates
    // and don't need periodic snapshot/meter/scope data.
    //
    // For backward compat, call startEventPolling() on mount if your
    // app uses Elementary event listeners.

    Log.d(TAG, "Audio engine initialized (channels=${nativeGetNumChannels()}, sampleRate=${nativeGetSampleRate()})")
  }

  external fun nativeGetSampleRate(): Int
  external fun nativeGetNumChannels(): Int
  external fun nativeIsDeviceRunning(): Boolean
  external fun nativeApplyInstructions(message: String)
  external fun nativeStartAudioEngine()
  external fun nativeStopDevice()
  external fun nativeStartDevice()
  external fun nativeLoadAudioResource(key: String, filePath: String, readback: Boolean): AudioResourceInfo?
  external fun nativeReadAudioResourcePCM(key: String, start: Double, count: Double): FloatArray?
  external fun nativeUnloadAudioResource(key: String): Boolean
  external fun nativeProcessQueuedEvents(): String
}
