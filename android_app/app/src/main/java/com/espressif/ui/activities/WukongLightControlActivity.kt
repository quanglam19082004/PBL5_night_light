package com.espressif.ui.activities

import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.TextUtils
import android.util.Log
import android.view.Gravity
import android.view.View
import android.widget.SeekBar
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import com.espressif.AppConstants
import com.espressif.AppConstants.Companion.UpdateEventType
import com.espressif.EspApplication
import com.espressif.JsonDataParser
import com.espressif.NetworkApiManager
import com.espressif.ble.BleLocalControlManager
import com.espressif.cloudapi.ApiResponseListener
import com.espressif.cloudapi.CloudException
import com.espressif.db.EspDatabase
import com.espressif.rainmaker.R
import com.espressif.rainmaker.databinding.ActivityWukongLightControlBinding
import com.espressif.ui.models.Device
import com.espressif.ui.models.EspNode
import com.espressif.ui.models.Param
import com.espressif.ui.models.UpdateEvent
import com.espressif.utils.InsetsUtils
import com.espressif.utils.ParamTransport
import com.espressif.utils.ParamTransportResolver
import com.google.android.material.card.MaterialCardView
import com.google.gson.JsonObject
import org.greenrobot.eventbus.EventBus
import org.greenrobot.eventbus.Subscribe
import org.greenrobot.eventbus.ThreadMode
import org.json.JSONException
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class WukongLightControlActivity : AppCompatActivity() {

    companion object {
        private const val TAG = "WukongLightControl"
        private const val NODE_DETAILS_ACTIVITY_REQUEST = 10

        private const val SLIDER_DEBOUNCE_MS = 180L
        private const val POLL_INTERVAL_MS = 5000L
        private const val USER_WRITE_GUARD_MS = 2500L
        private const val SCENE_RESYNC_DELAY_MS = 1200L

        const val DEFAULT_DEVICE_NAME = "Wukong Light"
        const val PARAM_POWER = "Power"
        const val PARAM_BRIGHTNESS = "Brightness"
        const val PARAM_HUE = "Hue"
        const val PARAM_SATURATION = "Saturation"
        const val PARAM_SCENE = "Scene"
        const val PARAM_SLEEP_TIMER = "Sleep Timer"
        const val PARAM_SCREEN_NIGHT_MODE = "Screen Night Mode"

        const val SCENE_MANUAL = "Manual"
        const val SCENE_WARM_SLEEP = "Warm Sleep"
        const val SCENE_BREATHING = "Breathing"
        const val SCENE_RAINBOW = "Rainbow"
        const val SCENE_READING = "Reading"

        private val LIGHT_DEVICE_TYPES = setOf(
            AppConstants.ESP_DEVICE_LIGHT_BULB,
            AppConstants.ESP_DEVICE_BULB_CCT,
            AppConstants.ESP_DEVICE_BULB_RGB,
            AppConstants.ESP_DEVICE_LIGHT
        )

        @JvmStatic
        fun shouldHandleDevice(device: Device?): Boolean {
            if (device == null) return false
            val devName = device.deviceName ?: ""
            val visibleName = device.userVisibleName ?: ""
            if (devName.contains("wukong", ignoreCase = true) ||
                visibleName.contains("wukong", ignoreCase = true)
            ) {
                return true
            }
            val type = device.deviceType ?: ""
            return LIGHT_DEVICE_TYPES.contains(type)
        }
    }

    private lateinit var binding: ActivityWukongLightControlBinding
    private lateinit var espApp: EspApplication
    private lateinit var networkApiManager: NetworkApiManager
    private val handler = Handler(Looper.getMainLooper())

    private var device: Device? = null
    private var nodeId: String? = null
    private var nodeStatus: Int = AppConstants.NODE_STATUS_OFFLINE
    private var timeStampOfStatus: Long = 0L

    // Active device parameter state (null-safe defaults)
    private var currentPower: Boolean = false
    private var currentBrightness: Int = 100
    private var currentHue: Int = 36
    private var currentSaturation: Int = 80
    private var currentScene: String = SCENE_MANUAL
    private var currentSleepTimer: Int = 0
    private var currentScreenNightMode: Boolean = false

    // Sync & debounce guards
    private var isUpdatingUiFromSync: Boolean = false
    private var isUserDraggingSlider: Boolean = false
    private var isPollingActive: Boolean = false
    private var lastUserWriteTime: Long = 0L

    private var dirtyBrightness: Boolean = false
    private var dirtyHue: Boolean = false
    private var dirtySaturation: Boolean = false
    private var dirtySleepTimer: Boolean = false

    private var lastSentBrightness: Int = -1
    private var lastSentHue: Int = -1
    private var lastSentSaturation: Int = -1
    private var lastSentSleepTimer: Int = -1

    private val sliderDebounceRunnable = Runnable {
        flushDirtySliderParams(force = false)
    }

    private val pollRunnable = object : Runnable {
        override fun run() {
            if (!isPollingActive) return
            fetchLatestParamValues()
        }
    }

    private val sceneResyncRunnable = Runnable {
        if (!isFinishing && !isDestroyed) {
            fetchLatestParamValues(reschedule = false)
        }
    }

    private data class SceneChipBinding(
        val sceneName: String,
        val card: MaterialCardView,
        val label: TextView
    )

    private data class TimerChipBinding(
        val minutes: Int,
        val card: MaterialCardView,
        val label: TextView
    )

    private lateinit var sceneChips: List<SceneChipBinding>
    private lateinit var timerChips: List<TimerChipBinding>

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        binding = ActivityWukongLightControlBinding.inflate(layoutInflater)
        setContentView(binding.root)

        espApp = applicationContext as EspApplication
        networkApiManager = NetworkApiManager(applicationContext)
        device = intent.getParcelableExtra(AppConstants.KEY_ESP_DEVICE)

        if (device == null || TextUtils.isEmpty(device?.nodeId)) {
            Log.e(TAG, "Device or nodeId is null, finishing")
            finish()
            return
        }

        nodeId = device!!.nodeId
        if (!espApp.nodeMap.containsKey(nodeId)) {
            loadNodeFromLocalStorage(nodeId)
            espApp.setAppState(EspApplication.AppState.GET_DATA_SUCCESS)
        }

        val node = espApp.nodeMap[nodeId]
        if (node == null) {
            Log.e(TAG, "Node not found in nodeMap for nodeId: $nodeId")
            finish()
            return
        }

        nodeStatus = node.nodeStatus
        timeStampOfStatus = node.timeStampOfStatus

        InsetsUtils.applyBottomInsetToScrollable(binding.scrollContent)
        initViewBindings()
        setupHueTrack()
        bindInteractions()
        syncFromNodeMap(force = true)
    }

    override fun onResume() {
        super.onResume()
        if (!EventBus.getDefault().isRegistered(this)) {
            EventBus.getDefault().register(this)
        }
        getNodeDetails()
        checkBleLocalControl()
        startPolling()
    }

    override fun onPause() {
        super.onPause()
        stopPolling()
        handler.removeCallbacks(sliderDebounceRunnable)
        handler.removeCallbacks(sceneResyncRunnable)
        if (EventBus.getDefault().isRegistered(this)) {
            EventBus.getDefault().unregister(this)
        }
    }

    override fun onDestroy() {
        stopPolling()
        handler.removeCallbacksAndMessages(null)
        super.onDestroy()
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == NODE_DETAILS_ACTIVITY_REQUEST && resultCode == RESULT_OK) {
            finish()
        }
    }

    @Subscribe(threadMode = ThreadMode.MAIN)
    fun onEvent(event: UpdateEvent) {
        when (event.eventType) {
            UpdateEventType.EVENT_DEVICE_STATUS_UPDATE,
            UpdateEventType.EVENT_LOCAL_DEVICE_UPDATE,
            UpdateEventType.EVENT_DEVICE_ONLINE,
            UpdateEventType.EVENT_DEVICE_OFFLINE -> syncFromNodeMap(force = false)
            UpdateEventType.EVENT_DEVICE_REMOVED -> {
                if (nodeId != null && !espApp.nodeMap.containsKey(nodeId)) {
                    finish()
                }
            }
            else -> Unit
        }
    }

    private fun initViewBindings() {
        sceneChips = listOf(
            SceneChipBinding(SCENE_MANUAL, binding.chipSceneManual, binding.tvSceneManual),
            SceneChipBinding(SCENE_WARM_SLEEP, binding.chipSceneWarmSleep, binding.tvSceneWarmSleep),
            SceneChipBinding(SCENE_BREATHING, binding.chipSceneBreathing, binding.tvSceneBreathing),
            SceneChipBinding(SCENE_RAINBOW, binding.chipSceneRainbow, binding.tvSceneRainbow),
            SceneChipBinding(SCENE_READING, binding.chipSceneReading, binding.tvSceneReading)
        )

        timerChips = listOf(
            TimerChipBinding(0, binding.chipTimer0, binding.tvTimer0),
            TimerChipBinding(15, binding.chipTimer15, binding.tvTimer15),
            TimerChipBinding(30, binding.chipTimer30, binding.tvTimer30),
            TimerChipBinding(60, binding.chipTimer60, binding.tvTimer60)
        )
    }

    private fun bindInteractions() {
        binding.btnBack.setOnClickListener { finish() }

        binding.btnNodeInfo.setOnClickListener {
            openNodeDetails()
        }

        binding.swipeRefresh.setColorSchemeColors(
            ContextCompat.getColor(this, R.color.colorPrimary),
            ContextCompat.getColor(this, R.color.colorAccent)
        )
        binding.swipeRefresh.setOnRefreshListener {
            getNodeDetails()
        }

        binding.btnPower.setOnClickListener {
            animatePowerTap()
            currentPower = !currentPower
            updateLampAndPowerUi()
            sendImmediateParam(PARAM_POWER, currentPower)
        }

        setupColorAndBrightnessSeekBars()
        setupSceneChips()
        setupSleepTimerControls()

        binding.switchScreenNightMode.setOnCheckedChangeListener { _, isChecked ->
            if (isUpdatingUiFromSync) return@setOnCheckedChangeListener
            currentScreenNightMode = isChecked
            sendImmediateParam(PARAM_SCREEN_NIGHT_MODE, isChecked)
        }

        binding.btnSchedules.setOnClickListener {
            openSchedulesPage()
        }

        binding.btnFirmwareOta.setOnClickListener {
            openFirmwareOta()
        }
    }

    private fun setupColorAndBrightnessSeekBars() {
        // Brightness: 1..100 (SeekBar progress 0..99 -> value = progress + 1)
        binding.seekbarBrightness.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onStartTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = true
                stopPolling()
            }

            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                if (!fromUser || isUpdatingUiFromSync) return
                currentBrightness = (progress + 1).coerceIn(1, 100)
                dirtyBrightness = true
                switchToManualScenePreview()
                updateColorLabelsAndPreview()
                scheduleDebouncedSliderCommit()
            }

            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = false
                handler.removeCallbacks(sliderDebounceRunnable)
                flushDirtySliderParams(force = true)
                startPolling()
            }
        })

        // Hue: 0..360
        binding.seekbarHue.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onStartTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = true
                stopPolling()
            }

            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                if (!fromUser || isUpdatingUiFromSync) return
                currentHue = progress.coerceIn(0, 360)
                dirtyHue = true
                switchToManualScenePreview()
                updateSaturationTrack(currentHue)
                updateColorLabelsAndPreview()
                scheduleDebouncedSliderCommit()
            }

            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = false
                handler.removeCallbacks(sliderDebounceRunnable)
                flushDirtySliderParams(force = true)
                startPolling()
            }
        })

        // Saturation: 0..100
        binding.seekbarSaturation.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onStartTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = true
                stopPolling()
            }

            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                if (!fromUser || isUpdatingUiFromSync) return
                currentSaturation = progress.coerceIn(0, 100)
                dirtySaturation = true
                switchToManualScenePreview()
                updateColorLabelsAndPreview()
                scheduleDebouncedSliderCommit()
            }

            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = false
                handler.removeCallbacks(sliderDebounceRunnable)
                flushDirtySliderParams(force = true)
                startPolling()
            }
        })
    }

    private fun setupSceneChips() {
        for (chip in sceneChips) {
            chip.card.setOnClickListener {
                currentScene = chip.sceneName
                updateSceneChipsUi()
                updateHeroSummary()
                sendImmediateParam(PARAM_SCENE, chip.sceneName)

                // Re-sync after firmware switches to the scene's preset HSV/brightness
                handler.removeCallbacks(sceneResyncRunnable)
                handler.postDelayed(sceneResyncRunnable, SCENE_RESYNC_DELAY_MS)
            }
        }
    }

    private fun setupSleepTimerControls() {
        for (chip in timerChips) {
            chip.card.setOnClickListener {
                handler.removeCallbacks(sliderDebounceRunnable)
                dirtySleepTimer = false
                currentSleepTimer = chip.minutes
                isUpdatingUiFromSync = true
                binding.seekbarSleepTimer.progress = (chip.minutes / 5).coerceIn(0, 24)
                isUpdatingUiFromSync = false
                updateSleepTimerUi()
                sendImmediateParam(PARAM_SLEEP_TIMER, chip.minutes)
            }
        }

        // Sleep Timer: 0..120 step 5 (SeekBar progress 0..24 -> minutes = progress * 5)
        binding.seekbarSleepTimer.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onStartTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = true
                stopPolling()
            }

            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                if (!fromUser || isUpdatingUiFromSync) return
                currentSleepTimer = (progress * 5).coerceIn(0, 120)
                dirtySleepTimer = true
                updateSleepTimerUi()
                scheduleDebouncedSliderCommit()
            }

            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                isUserDraggingSlider = false
                handler.removeCallbacks(sliderDebounceRunnable)
                flushDirtySliderParams(force = true)
                startPolling()
            }
        })
    }

    private fun switchToManualScenePreview() {
        if (!currentScene.equals(SCENE_MANUAL, ignoreCase = true)) {
            currentScene = SCENE_MANUAL
            updateSceneChipsUi()
        }
    }

    private fun scheduleDebouncedSliderCommit() {
        handler.removeCallbacks(sliderDebounceRunnable)
        handler.postDelayed(sliderDebounceRunnable, SLIDER_DEBOUNCE_MS)
    }

    private fun flushDirtySliderParams(force: Boolean) {
        val jsonParam = JsonObject()
        var hasChanges = false

        if (dirtyBrightness && (force || currentBrightness != lastSentBrightness)) {
            jsonParam.addProperty(PARAM_BRIGHTNESS, currentBrightness)
            lastSentBrightness = currentBrightness
            dirtyBrightness = false
            hasChanges = true
        }
        if (dirtyHue && (force || currentHue != lastSentHue)) {
            jsonParam.addProperty(PARAM_HUE, currentHue)
            lastSentHue = currentHue
            dirtyHue = false
            hasChanges = true
        }
        if (dirtySaturation && (force || currentSaturation != lastSentSaturation)) {
            jsonParam.addProperty(PARAM_SATURATION, currentSaturation)
            lastSentSaturation = currentSaturation
            dirtySaturation = false
            hasChanges = true
        }
        if (dirtySleepTimer && (force || currentSleepTimer != lastSentSleepTimer)) {
            jsonParam.addProperty(PARAM_SLEEP_TIMER, currentSleepTimer)
            lastSentSleepTimer = currentSleepTimer
            dirtySleepTimer = false
            hasChanges = true
        }

        if (!hasChanges) return

        val body = JsonObject()
        body.add(resolvedDeviceName(), jsonParam)
        sendParamPayload(body)
    }

    private fun sendImmediateParam(paramName: String, value: Any) {
        val jsonParam = JsonObject()
        when (value) {
            is Boolean -> jsonParam.addProperty(paramName, value)
            is Number -> jsonParam.addProperty(paramName, value.toInt())
            is String -> jsonParam.addProperty(paramName, value)
        }
        val body = JsonObject()
        body.add(resolvedDeviceName(), jsonParam)
        sendParamPayload(body)
    }

    private fun sendParamPayload(body: JsonObject) {
        val targetNodeId = nodeId ?: return
        lastUserWriteTime = System.currentTimeMillis()
        applyOptimisticPayloadToNodeMap(body)

        networkApiManager.updateParamValue(targetNodeId, body, object : ApiResponseListener {
            override fun onSuccess(data: Bundle?) {
                Log.d(TAG, "Updated params: $body")
            }

            override fun onResponseFailure(exception: Exception) {
                Log.e(TAG, "Param update failed: ${exception.message}")
                runOnUiThread {
                    val msg = if (exception is CloudException && !TextUtils.isEmpty(exception.message)) {
                        exception.message
                    } else {
                        getString(R.string.error_param_update)
                    }
                    Toast.makeText(this@WukongLightControlActivity, msg, Toast.LENGTH_SHORT).show()
                }
            }

            override fun onNetworkFailure(exception: Exception) {
                Log.e(TAG, "Param update network error: ${exception.message}")
                runOnUiThread {
                    Toast.makeText(
                        this@WukongLightControlActivity,
                        getString(R.string.error_param_update),
                        Toast.LENGTH_SHORT
                    ).show()
                }
            }
        })
    }

    private fun applyOptimisticPayloadToNodeMap(body: JsonObject) {
        val targetNodeId = nodeId ?: return
        val node = espApp.nodeMap[targetNodeId] ?: return
        val devName = resolvedDeviceName()
        val payloadObj = body.getAsJsonObject(devName) ?: return
        val targetDevice = findMatchingDevice(node) ?: return
        val params = targetDevice.params ?: return

        for (param in params) {
            val name = param?.name ?: continue
            if (!payloadObj.has(name)) continue
            val elem = payloadObj.get(name) ?: continue
            try {
                when {
                    elem.isJsonPrimitive && elem.asJsonPrimitive.isBoolean -> {
                        val b = elem.asBoolean
                        param.switchStatus = b
                        param.labelValue = if (b) "true" else "false"
                    }
                    elem.isJsonPrimitive && elem.asJsonPrimitive.isNumber -> {
                        val num = elem.asInt
                        param.value = num.toDouble()
                        param.labelValue = num.toString()
                    }
                    elem.isJsonPrimitive && elem.asJsonPrimitive.isString -> {
                        param.labelValue = elem.asString
                    }
                }
            } catch (e: Exception) {
                Log.w(TAG, "Optimistic cache update skipped for $name: ${e.message}")
            }
        }
    }

    private fun syncFromNodeMap(force: Boolean) {
        val targetNodeId = nodeId ?: return
        val node = espApp.nodeMap[targetNodeId]
        if (node == null) {
            finish()
            return
        }

        nodeStatus = node.nodeStatus
        timeStampOfStatus = node.timeStampOfStatus
        updateHeaderStatusUi()

        val matchedDevice = findMatchingDevice(node) ?: device ?: return
        device = Device(matchedDevice)

        val displayTitle = matchedDevice.userVisibleName?.takeIf { it.isNotBlank() }
            ?: matchedDevice.deviceName?.takeIf { it.isNotBlank() }
            ?: DEFAULT_DEVICE_NAME
        binding.tvDeviceTitle.text = displayTitle

        val withinWriteGuard = System.currentTimeMillis() - lastUserWriteTime < USER_WRITE_GUARD_MS
        if (!force && (isUserDraggingSlider || withinWriteGuard)) {
            return
        }

        val params = matchedDevice.params
        if (params != null) {
            readBooleanParam(params, PARAM_POWER, AppConstants.PARAM_TYPE_POWER)?.let {
                currentPower = it
            }
            readIntParam(params, PARAM_BRIGHTNESS, AppConstants.PARAM_TYPE_BRIGHTNESS)?.let {
                currentBrightness = it.coerceIn(1, 100)
            }
            readIntParam(params, PARAM_HUE, AppConstants.PARAM_TYPE_HUE)?.let {
                currentHue = it.coerceIn(0, 360)
            }
            readIntParam(params, PARAM_SATURATION, AppConstants.PARAM_TYPE_SATURATION)?.let {
                currentSaturation = it.coerceIn(0, 100)
            }
            readStringParam(params, PARAM_SCENE)?.let { sceneVal ->
                if (sceneVal.isNotBlank()) {
                    currentScene = sceneVal
                }
            }
            readIntParam(params, PARAM_SLEEP_TIMER, null)?.let {
                currentSleepTimer = it.coerceIn(0, 120)
            }
            readBooleanParam(params, PARAM_SCREEN_NIGHT_MODE, null)?.let {
                currentScreenNightMode = it
            }
        }

        renderFullControlsFromState()
    }

    private fun renderFullControlsFromState() {
        isUpdatingUiFromSync = true
        try {
            binding.seekbarBrightness.progress = (currentBrightness - 1).coerceIn(0, 99)
            binding.seekbarHue.progress = currentHue.coerceIn(0, 360)
            binding.seekbarSaturation.progress = currentSaturation.coerceIn(0, 100)
            binding.seekbarSleepTimer.progress = (currentSleepTimer / 5).coerceIn(0, 24)
            binding.switchScreenNightMode.isChecked = currentScreenNightMode
            updateSaturationTrack(currentHue)
        } finally {
            isUpdatingUiFromSync = false
        }

        updateLampAndPowerUi()
        updateColorLabelsAndPreview()
        updateSceneChipsUi()
        updateSleepTimerUi()
    }

    private fun updateHeaderStatusUi() {
        val isOnline = isNodeOnline()
        binding.viewStatusDot.setBackgroundResource(
            if (isOnline) R.drawable.bg_wukong_status_dot_online
            else R.drawable.bg_wukong_status_dot_offline
        )

        binding.tvConnectionStatus.text = when (nodeStatus) {
            AppConstants.NODE_STATUS_LOCAL -> getString(R.string.wukong_status_local_wlan)
            AppConstants.NODE_STATUS_BLE_LOCAL -> getString(R.string.wukong_status_local_ble)
            AppConstants.NODE_STATUS_ONLINE,
            AppConstants.NODE_STATUS_REMOTELY_CONTROLLABLE,
            AppConstants.NODE_STATUS_MATTER_LOCAL -> getString(R.string.wukong_status_online)
            else -> formatOfflineStatus()
        }

        binding.tvSleepReadyBadge.visibility = if (!currentPower) View.VISIBLE else View.GONE
    }

    private fun formatOfflineStatus(): String {
        if (timeStampOfStatus <= 0L) {
            return getString(R.string.wukong_status_offline)
        }
        val sdf = SimpleDateFormat("HH:mm", Locale.getDefault())
        return "${getString(R.string.wukong_status_offline)} • ${sdf.format(Date(timeStampOfStatus))}"
    }

    private fun updateLampAndPowerUi() {
        binding.viewLampGlow.updateLampState(
            currentHue.toFloat(),
            currentSaturation.toFloat(),
            currentBrightness,
            currentPower
        )

        val activeColor = binding.viewLampGlow.getActiveColor()
        val goldColor = ContextCompat.getColor(this, R.color.colorPrimary)
        val borderDefault = ContextCompat.getColor(this, R.color.color_border)
        val cardSurface = ContextCompat.getColor(this, R.color.color_card_background)
        val onPrimary = ContextCompat.getColor(this, R.color.color_on_primary)
        val textSecondary = ContextCompat.getColor(this, R.color.color_text_secondary)

        if (currentPower) {
            binding.btnPower.setCardBackgroundColor(activeColor)
            binding.btnPower.strokeColor = goldColor
            binding.ivPowerIcon.imageTintList = ColorStateList.valueOf(onPrimary)
        } else {
            binding.btnPower.setCardBackgroundColor(cardSurface)
            binding.btnPower.strokeColor = borderDefault
            binding.ivPowerIcon.imageTintList = ColorStateList.valueOf(textSecondary)
        }

        binding.tvSleepReadyBadge.visibility = if (!currentPower) View.VISIBLE else View.GONE
        updateHeroSummary()
    }

    private fun updateColorLabelsAndPreview() {
        binding.tvBrightnessValue.text = "${currentBrightness}%"
        binding.tvHueValue.text = "${currentHue}°"
        binding.tvSaturationValue.text = "${currentSaturation}%"

        binding.viewLampGlow.updateLampState(
            currentHue.toFloat(),
            currentSaturation.toFloat(),
            currentBrightness,
            currentPower
        )
        val swatchColor = Color.HSVToColor(
            floatArrayOf(currentHue.toFloat(), currentSaturation / 100f, 1f)
        )
        binding.cardColorSwatch.setCardBackgroundColor(swatchColor)
        if (currentPower) {
            binding.btnPower.setCardBackgroundColor(swatchColor)
        }
        updateHeroSummary()
    }

    private fun updateHeroSummary() {
        binding.tvHeroSummary.text = if (currentPower) {
            "$currentScene • ${currentBrightness}%"
        } else {
            "${getString(R.string.wukong_sleep_ready)} • $currentScene"
        }
    }

    private fun updateSceneChipsUi() {
        val gold = ContextCompat.getColor(this, R.color.colorPrimary)
        val bgDefault = ContextCompat.getColor(this, R.color.color_background)
        val bgSelected = Color.parseColor("#26F5B041")
        val borderDefault = ContextCompat.getColor(this, R.color.color_border)
        val textSelected = ContextCompat.getColor(this, R.color.color_text)
        val textSecondary = ContextCompat.getColor(this, R.color.color_text_secondary)

        for (chip in sceneChips) {
            val isSelected = chip.sceneName.equals(currentScene, ignoreCase = true)
            chip.card.setCardBackgroundColor(if (isSelected) bgSelected else bgDefault)
            chip.card.strokeColor = if (isSelected) gold else borderDefault
            chip.card.strokeWidth = dpToPx(if (isSelected) 1.5f else 1f)
            chip.label.setTextColor(if (isSelected) textSelected else textSecondary)
        }
    }

    private fun updateSleepTimerUi() {
        binding.tvSleepTimerStatus.text = if (currentSleepTimer <= 0) {
            getString(R.string.wukong_timer_off)
        } else {
            getString(R.string.wukong_timer_remaining_fmt, currentSleepTimer)
        }

        val gold = ContextCompat.getColor(this, R.color.colorPrimary)
        val bgDefault = ContextCompat.getColor(this, R.color.color_background)
        val bgSelected = Color.parseColor("#26F5B041")
        val borderDefault = ContextCompat.getColor(this, R.color.color_border)
        val textSelected = ContextCompat.getColor(this, R.color.color_text)
        val textSecondary = ContextCompat.getColor(this, R.color.color_text_secondary)

        for (chip in timerChips) {
            val isSelected = chip.minutes == currentSleepTimer
            chip.card.setCardBackgroundColor(if (isSelected) bgSelected else bgDefault)
            chip.card.strokeColor = if (isSelected) gold else borderDefault
            chip.card.strokeWidth = dpToPx(if (isSelected) 1.5f else 1f)
            chip.label.setTextColor(if (isSelected) textSelected else textSecondary)
        }
    }

    private fun setupHueTrack() {
        val rainbow = intArrayOf(
            Color.parseColor("#FF0000"),
            Color.parseColor("#FFFF00"),
            Color.parseColor("#00FF00"),
            Color.parseColor("#00FFFF"),
            Color.parseColor("#0000FF"),
            Color.parseColor("#FF00FF"),
            Color.parseColor("#FF0000")
        )
        val gradient = GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, rainbow).apply {
            cornerRadius = dpToPx(4f).toFloat()
        }
        binding.seekbarHue.progressDrawable = wrapTrackDrawable(gradient)
    }

    private fun updateSaturationTrack(hue: Int) {
        val fullSatColor = Color.HSVToColor(floatArrayOf(hue.toFloat(), 1f, 1f))
        val gradient = GradientDrawable(
            GradientDrawable.Orientation.LEFT_RIGHT,
            intArrayOf(Color.WHITE, fullSatColor)
        ).apply {
            cornerRadius = dpToPx(4f).toFloat()
        }
        binding.seekbarSaturation.progressDrawable = wrapTrackDrawable(gradient)
    }

    private fun wrapTrackDrawable(drawable: GradientDrawable): LayerDrawable {
        return LayerDrawable(arrayOf(drawable)).apply {
            setId(0, android.R.id.background)
            setLayerHeight(0, dpToPx(8f))
            setLayerGravity(0, Gravity.CENTER_VERTICAL)
        }
    }

    private fun animatePowerTap() {
        binding.btnPower.animate()
            .scaleX(0.92f)
            .scaleY(0.92f)
            .setDuration(90L)
            .withEndAction {
                binding.btnPower.animate()
                    .scaleX(1f)
                    .scaleY(1f)
                    .setDuration(140L)
                    .start()
            }
            .start()
    }

    private fun getNodeDetails() {
        val targetNodeId = nodeId ?: return
        stopPolling()
        networkApiManager.getNodeDetails(targetNodeId, object : ApiResponseListener {
            override fun onSuccess(data: Bundle?) {
                runOnUiThread {
                    binding.swipeRefresh.isRefreshing = false
                    syncFromNodeMap(force = false)
                    startPolling()
                }
            }

            override fun onResponseFailure(exception: Exception) {
                runOnUiThread {
                    binding.swipeRefresh.isRefreshing = false
                    syncFromNodeMap(force = false)
                    startPolling()
                }
            }

            override fun onNetworkFailure(exception: Exception) {
                runOnUiThread {
                    binding.swipeRefresh.isRefreshing = false
                    syncFromNodeMap(force = false)
                    startPolling()
                }
            }
        })
    }

    private fun fetchLatestParamValues(reschedule: Boolean = true) {
        val targetNodeId = nodeId ?: return
        if (nodeStatus == AppConstants.NODE_STATUS_OFFLINE) {
            if (reschedule) scheduleNextPoll()
            return
        }

        networkApiManager.getParamsValues(targetNodeId, object : ApiResponseListener {
            override fun onSuccess(data: Bundle?) {
                runOnUiThread {
                    binding.swipeRefresh.isRefreshing = false
                    syncFromNodeMap(force = false)
                    if (reschedule) scheduleNextPoll()
                }
            }

            override fun onResponseFailure(exception: Exception) {
                runOnUiThread {
                    binding.swipeRefresh.isRefreshing = false
                    if (reschedule) scheduleNextPoll()
                }
            }

            override fun onNetworkFailure(exception: Exception) {
                runOnUiThread {
                    binding.swipeRefresh.isRefreshing = false
                    if (reschedule) scheduleNextPoll()
                }
            }
        })
    }

    private fun checkBleLocalControl() {
        val targetNodeId = nodeId ?: return
        val node = espApp.nodeMap[targetNodeId] ?: return
        if (node.getBleLocalCtrlInfo() == null) return
        if (ParamTransportResolver.preferredTransport(espApp, targetNodeId) != ParamTransport.BLE) return

        val bleManager = BleLocalControlManager.getInstance(this)
        if (bleManager.isConnected(targetNodeId)) {
            nodeStatus = AppConstants.NODE_STATUS_BLE_LOCAL
            node.nodeStatus = AppConstants.NODE_STATUS_BLE_LOCAL
            queryParamsViaBle(targetNodeId, bleManager)
        } else if (bleManager.isDiscovered(targetNodeId)) {
            bleManager.connectDevice(targetNodeId) { success ->
                if (success) {
                    runOnUiThread {
                        nodeStatus = AppConstants.NODE_STATUS_BLE_LOCAL
                        node.nodeStatus = AppConstants.NODE_STATUS_BLE_LOCAL
                        queryParamsViaBle(targetNodeId, bleManager)
                    }
                }
            }
        }
    }

    private fun queryParamsViaBle(targetNodeId: String, bleManager: BleLocalControlManager) {
        bleManager.queryParams(targetNodeId) { json ->
            if (json == null) return@queryParams
            val devName = resolvedDeviceName()
            if (!json.has(devName)) return@queryParams
            val node = espApp.nodeMap[targetNodeId] ?: return@queryParams
            val targetDevice = findMatchingDevice(node) ?: return@queryParams
            val deviceParams = json.optJSONObject(devName) ?: return@queryParams
            val params = targetDevice.params ?: return@queryParams

            for (param in params) {
                if (param != null && deviceParams.has(param.name)) {
                    JsonDataParser.setDeviceParamValue(deviceParams, targetDevice, param)
                }
            }
            runOnUiThread {
                syncFromNodeMap(force = false)
            }
        }
    }

    private fun startPolling() {
        isPollingActive = true
        scheduleNextPoll()
    }

    private fun stopPolling() {
        isPollingActive = false
        handler.removeCallbacks(pollRunnable)
    }

    private fun scheduleNextPoll() {
        handler.removeCallbacks(pollRunnable)
        if (isPollingActive) {
            handler.postDelayed(pollRunnable, POLL_INTERVAL_MS)
        }
    }

    private fun openNodeDetails() {
        val targetNodeId = nodeId ?: return
        val intent = Intent(this, NodeDetailsActivity::class.java)
        intent.putExtra(AppConstants.KEY_NODE_ID, targetNodeId)
        startActivityForResult(intent, NODE_DETAILS_ACTIVITY_REQUEST)
    }

    private fun openFirmwareOta() {
        val targetNodeId = nodeId ?: return
        val intent = Intent(this, FwUpdateActivity::class.java)
        intent.putExtra(AppConstants.KEY_NODE_ID, targetNodeId)
        startActivity(intent)
    }

    private fun openSchedulesPage() {
        val intent = Intent(this, EspMainActivity::class.java)
        intent.putExtra(AppConstants.KEY_LOAD_SCHEDULES_PAGE, true)
        intent.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP)
        startActivity(intent)
    }

    private fun loadNodeFromLocalStorage(targetNodeId: String?) {
        if (targetNodeId == null) return
        val espDatabase = EspDatabase.getInstance(applicationContext)
        val nodeList = espDatabase.nodeDao.nodesFromStorage
        for (node in nodeList) {
            if (node != null && node.nodeId == targetNodeId) {
                val configData = node.configData
                val paramData = node.paramData
                if (configData != null) {
                    try {
                        val parsed = JsonDataParser.setNodeConfig(node, JSONObject(configData))
                        if (paramData != null) {
                            JsonDataParser.setAllParams(espApp, parsed, JSONObject(paramData))
                        }
                        espApp.nodeMap[parsed.nodeId] = parsed
                    } catch (e: JSONException) {
                        Log.e(TAG, "Error loading cached node", e)
                    }
                }
                break
            }
        }
    }

    private fun findMatchingDevice(node: EspNode): Device? {
        val devices = node.devices ?: return null
        val targetName = device?.deviceName
        if (!targetName.isNullOrEmpty()) {
            devices.firstOrNull { targetName == it.deviceName }?.let { return it }
        }
        devices.firstOrNull { DEFAULT_DEVICE_NAME.equals(it.deviceName, ignoreCase = true) }?.let { return it }
        return devices.firstOrNull { shouldHandleDevice(it) } ?: devices.firstOrNull()
    }

    private fun resolvedDeviceName(): String {
        val name = device?.deviceName
        return if (!name.isNullOrEmpty()) name else DEFAULT_DEVICE_NAME
    }

    private fun isNodeOnline(): Boolean {
        return nodeStatus == AppConstants.NODE_STATUS_ONLINE ||
            nodeStatus == AppConstants.NODE_STATUS_LOCAL ||
            nodeStatus == AppConstants.NODE_STATUS_MATTER_LOCAL ||
            nodeStatus == AppConstants.NODE_STATUS_REMOTELY_CONTROLLABLE ||
            nodeStatus == AppConstants.NODE_STATUS_BLE_LOCAL
    }

    private fun findParam(params: List<Param>, exactName: String, fallbackType: String?): Param? {
        params.firstOrNull { exactName == it.name }?.let { return it }
        params.firstOrNull { exactName.equals(it.name, ignoreCase = true) }?.let { return it }
        if (!fallbackType.isNullOrEmpty()) {
            params.firstOrNull { fallbackType == it.paramType }?.let { return it }
        }
        return null
    }

    private fun readBooleanParam(params: List<Param>, exactName: String, fallbackType: String?): Boolean? {
        val param = findParam(params, exactName, fallbackType) ?: return null
        val label = param.labelValue
        if (label != null) {
            if (label.equals("true", ignoreCase = true)) return true
            if (label.equals("false", ignoreCase = true)) return false
        }
        return param.switchStatus
    }

    private fun readIntParam(params: List<Param>, exactName: String, fallbackType: String?): Int? {
        val param = findParam(params, exactName, fallbackType) ?: return null
        val label = param.labelValue
        if (!label.isNullOrBlank()) {
            label.toDoubleOrNull()?.let { return it.toInt() }
        }
        return param.value.toInt()
    }

    private fun readStringParam(params: List<Param>, exactName: String): String? {
        val param = findParam(params, exactName, null) ?: return null
        return param.labelValue
    }

    private fun dpToPx(dp: Float): Int {
        return (dp * resources.displayMetrics.density).toInt()
    }
}
