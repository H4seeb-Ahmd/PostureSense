package com.cb.posturesense.app

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.util.Locale
import kotlin.math.abs
import kotlin.math.roundToInt

enum class ParameterField {
    FWD,
    BWD,
    DELAY
}

enum class DevicePowerStatus {
    ON,
    OFF
}

data class PostureUiState(
    val connectionState: BleConnectionState = BleConnectionState.DISCONNECTED,
    val deviceStatus: DevicePowerStatus = DevicePowerStatus.ON,
    val signedAngle: Float = 0f,
    val fwdThreshold: Float = 20f,
    val bwdThreshold: Float = 20f,
    val delaySeconds: Float = 5f,
    val unlockedFields: Set<ParameterField> = emptySet(),
    val draftValues: Map<ParameterField, String> = emptyMap()
)

class PostureViewModel(application: Application) : AndroidViewModel(application) {

    private val bleManager = BlePostureManager(application.applicationContext)

    private val _uiState = MutableStateFlow(PostureUiState())
    val uiState: StateFlow<PostureUiState> = _uiState.asStateFlow()

    private val _toastMessages = MutableSharedFlow<String>(extraBufferCapacity = 16)
    val toastMessages: SharedFlow<String> = _toastMessages.asSharedFlow()

    // Matches: Angle: 12.3 | Fwd: 20.0 | Back: 15.0 | Delay: 5.0s | Status: ON
    private val telemetryRegex = Regex(
        """Angle:\s*([-+]?\d+(?:\.\d+)?)\s*\|\s*Fwd:\s*([-+]?\d+(?:\.\d+)?)\s*\|\s*Back:\s*([-+]?\d+(?:\.\d+)?)\s*\|\s*Delay:\s*([-+]?\d+(?:\.\d+)?)s?\s*\|\s*Status:\s*(ON|OFF)""",
        RegexOption.IGNORE_CASE
    )

    init {
        viewModelScope.launch {
            bleManager.connectionState.collect { connState ->
                _uiState.update { state ->
                    if (connState == BleConnectionState.DISCONNECTED) {
                        state.copy(
                            connectionState = connState,
                            deviceStatus = DevicePowerStatus.ON
                        )
                    } else {
                        state.copy(connectionState = connState)
                    }
                }
            }
        }

        viewModelScope.launch {
            bleManager.incomingLines.collect { line ->
                processIncomingLine(line)
            }
        }

        viewModelScope.launch {
            bleManager.statusMessages.collect { msg ->
                _toastMessages.tryEmit(msg)
            }
        }
    }

    fun hasBlePermissions(): Boolean = bleManager.hasBlePermissions()

    fun connect() {
        bleManager.startScanAndConnect()
    }

    fun disconnect() {
        bleManager.disconnect()
    }

    fun sendZero() {
        if (bleManager.sendCommand("ZERO")) {
            _toastMessages.tryEmit("Zeroing sensor...")
        }
    }

    fun onLockedFieldTapped() {
        _toastMessages.tryEmit("Long press to edit")
    }

    fun unlockField(field: ParameterField) {
        _uiState.update { state ->
            val currentVal = when (field) {
                ParameterField.FWD -> formatNumber(state.fwdThreshold)
                ParameterField.BWD -> formatNumber(state.bwdThreshold)
                ParameterField.DELAY -> formatNumber(state.delaySeconds)
            }
            state.copy(
                unlockedFields = state.unlockedFields + field,
                draftValues = state.draftValues + (field to currentVal)
            )
        }
    }

    fun updateDraft(field: ParameterField, newText: String) {
        // Allow digits and at most one decimal point
        val filtered = buildString {
            var hasDot = false
            for (ch in newText) {
                if (ch.isDigit()) {
                    append(ch)
                } else if (ch == '.' && !hasDot) {
                    hasDot = true
                    append(ch)
                }
            }
        }
        _uiState.update { state ->
            state.copy(draftValues = state.draftValues + (field to filtered))
        }
    }

    fun cancelEdit(field: ParameterField) {
        _uiState.update { state ->
            state.copy(
                unlockedFields = state.unlockedFields - field,
                draftValues = state.draftValues - field
            )
        }
    }

    fun saveField(field: ParameterField) {
        val state = _uiState.value
        val rawText = state.draftValues[field]?.trim().orEmpty()
        val parsed = rawText.toFloatOrNull()

        if (parsed == null) {
            _toastMessages.tryEmit("Enter a valid number.")
            return
        }

        when (field) {
            ParameterField.FWD -> {
                if (parsed < 5f || parsed > 90f) {
                    _toastMessages.tryEmit("FWD must be between 5° and 90°.")
                    return
                }
                val formattedCmd = formatCommandDecimal(parsed)
                if (bleManager.sendCommand("FWD $formattedCmd")) {
                    _uiState.update {
                        it.copy(
                            fwdThreshold = parsed,
                            unlockedFields = it.unlockedFields - field,
                            draftValues = it.draftValues - field
                        )
                    }
                }
            }

            ParameterField.BWD -> {
                if (parsed < 5f || parsed > 90f) {
                    _toastMessages.tryEmit("BWD must be between 5° and 90°.")
                    return
                }
                val formattedCmd = formatCommandDecimal(parsed)
                if (bleManager.sendCommand("BACK $formattedCmd")) {
                    _uiState.update {
                        it.copy(
                            bwdThreshold = parsed,
                            unlockedFields = it.unlockedFields - field,
                            draftValues = it.draftValues - field
                        )
                    }
                }
            }

            ParameterField.DELAY -> {
                if (parsed < 0f || parsed > 120f) {
                    _toastMessages.tryEmit("DELAY must be between 0s and 120s.")
                    return
                }
                val delayMs = (parsed.toDouble() * 1000.0).roundToInt().coerceIn(0, 120_000)
                if (bleManager.sendCommand("DELAY $delayMs")) {
                    _uiState.update {
                        it.copy(
                            delaySeconds = delayMs / 1000f,
                            unlockedFields = it.unlockedFields - field,
                            draftValues = it.draftValues - field
                        )
                    }
                }
            }
        }
    }

    private fun processIncomingLine(line: String) {
        val match = telemetryRegex.find(line)
        if (match != null) {
            val rawAngle = match.groupValues[1].toFloatOrNull() ?: return
            val fwd = match.groupValues[2].toFloatOrNull() ?: return
            val back = match.groupValues[3].toFloatOrNull() ?: return
            val delaySec = match.groupValues[4].toFloatOrNull() ?: return
            val status = if (match.groupValues[5].equals("OFF", ignoreCase = true)) {
                DevicePowerStatus.OFF
            } else {
                DevicePowerStatus.ON
            }

            val signed = normalizeSignedAngle(rawAngle)

            _uiState.update { current ->
                current.copy(
                    signedAngle = signed,
                    deviceStatus = status,
                    // Pause telemetry overwrites on any field currently unlocked for editing
                    fwdThreshold = if (ParameterField.FWD in current.unlockedFields) current.fwdThreshold else fwd,
                    bwdThreshold = if (ParameterField.BWD in current.unlockedFields) current.bwdThreshold else back,
                    delaySeconds = if (ParameterField.DELAY in current.unlockedFields) current.delaySeconds else delaySec
                )
            }
            return
        }

        // Surface ACK, ERR, and calibration feedback without affecting telemetry state
        when {
            line.startsWith("ACK,", ignoreCase = true) ||
                    line.startsWith("ERR,", ignoreCase = true) ||
                    line.contains("Zeroed", ignoreCase = true) -> {
                _toastMessages.tryEmit(line)
            }
        }
    }

    private fun normalizeSignedAngle(rawAngle: Float): Float {
        val wrapped = ((rawAngle % 360f) + 360f) % 360f
        return if (wrapped > 180f) wrapped - 360f else wrapped
    }

    override fun onCleared() {
        super.onCleared()
        bleManager.release()
    }
}

fun formatNumber(value: Float): String {
    val rounded = value.roundToInt()
    return if (abs(value - rounded) < 0.05f) {
        rounded.toString()
    } else {
        String.format(Locale.US, "%.1f", value)
    }
}

private fun formatCommandDecimal(value: Float): String {
    val rounded = value.roundToInt()
    return if (abs(value - rounded) < 0.001f) {
        rounded.toString()
    } else {
        String.format(Locale.US, "%.1f", value)
    }
}