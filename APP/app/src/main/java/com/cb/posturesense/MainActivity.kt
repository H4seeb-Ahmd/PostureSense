package com.cb.posturesense.app

import android.Manifest
import android.os.Build
import android.os.Bundle
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.LockOpen
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.roundToInt
import kotlin.math.sin

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            PostureSenseTheme {
                PostureSenseScreen()
            }
        }
    }
}

@Composable
private fun PostureSenseTheme(content: @Composable () -> Unit) {
    val colorScheme = lightColorScheme(
        primary = Color(0xFF1565C0),
        onPrimary = Color.White,
        primaryContainer = Color(0xFFD6E4FF),
        onPrimaryContainer = Color(0xFF001B3E),
        secondary = Color(0xFF455A64),
        surface = Color(0xFFF8FAFC),
        onSurface = Color(0xFF0F172A),
        surfaceVariant = Color(0xFFE2E8F0),
        onSurfaceVariant = Color(0xFF475569),
        outline = Color(0xFFCBD5E1)
    )
    MaterialTheme(
        colorScheme = colorScheme,
        content = content
    )
}

@Composable
fun PostureSenseScreen(viewModel: PostureViewModel = viewModel()) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val context = LocalContext.current

    val requiredPermissions = remember {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            arrayOf(
                Manifest.permission.BLUETOOTH_SCAN,
                Manifest.permission.BLUETOOTH_CONNECT
            )
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }
    }

    val permissionLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.RequestMultiplePermissions()
    ) { results ->
        val allGranted = results.values.all { it }
        if (allGranted) {
            viewModel.connect()
        } else {
            Toast.makeText(
                context,
                "Bluetooth permission is required to connect to PostureMonitor-C3.",
                Toast.LENGTH_SHORT
            ).show()
        }
    }

    LaunchedEffect(Unit) {
        viewModel.toastMessages.collect { message ->
            Toast.makeText(context, message, Toast.LENGTH_SHORT).show()
        }
    }

    Scaffold(
        containerColor = MaterialTheme.colorScheme.surface
    ) { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
                .imePadding()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 14.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            // 1. Top Header Row
            TopHeaderRow()

            Spacer(modifier = Modifier.height(14.dp))

            // 2. Compact BLE Connection Bar
            BleConnectionBar(
                connectionState = uiState.connectionState,
                deviceStatus = uiState.deviceStatus,
                onConnectClick = {
                    if (viewModel.hasBlePermissions()) {
                        viewModel.connect()
                    } else {
                        permissionLauncher.launch(requiredPermissions)
                    }
                },
                onDisconnectClick = { viewModel.disconnect() }
            )

            Spacer(modifier = Modifier.height(22.dp))

            // 3. Center Circular Angle Gauge
            PostureAngleGauge(
                signedAngle = uiState.signedAngle,
                fwdThreshold = uiState.fwdThreshold,
                bwdThreshold = uiState.bwdThreshold,
                modifier = Modifier
                    .fillMaxWidth(0.74f)
                    .widthIn(max = 270.dp)
                    .aspectRatio(1f)
            )

            Spacer(modifier = Modifier.height(24.dp))

            // 4. Locked Parameter Rows (Long-Press to Edit)
            Column(
                modifier = Modifier.fillMaxWidth(),
                verticalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                LockableParameterRow(
                    label = "FWD",
                    unit = "°",
                    valueText = formatNumber(uiState.fwdThreshold),
                    draftText = uiState.draftValues[ParameterField.FWD] ?: "",
                    isUnlocked = ParameterField.FWD in uiState.unlockedFields,
                    onLockedTap = { viewModel.onLockedFieldTapped() },
                    onLongPressUnlock = { viewModel.unlockField(ParameterField.FWD) },
                    onDraftChange = { viewModel.updateDraft(ParameterField.FWD, it) },
                    onSave = { viewModel.saveField(ParameterField.FWD) },
                    onCancel = { viewModel.cancelEdit(ParameterField.FWD) }
                )

                LockableParameterRow(
                    label = "BWD",
                    unit = "°",
                    valueText = formatNumber(uiState.bwdThreshold),
                    draftText = uiState.draftValues[ParameterField.BWD] ?: "",
                    isUnlocked = ParameterField.BWD in uiState.unlockedFields,
                    onLockedTap = { viewModel.onLockedFieldTapped() },
                    onLongPressUnlock = { viewModel.unlockField(ParameterField.BWD) },
                    onDraftChange = { viewModel.updateDraft(ParameterField.BWD, it) },
                    onSave = { viewModel.saveField(ParameterField.BWD) },
                    onCancel = { viewModel.cancelEdit(ParameterField.BWD) }
                )

                LockableParameterRow(
                    label = "DELAY",
                    unit = "s",
                    valueText = formatNumber(uiState.delaySeconds),
                    draftText = uiState.draftValues[ParameterField.DELAY] ?: "",
                    isUnlocked = ParameterField.DELAY in uiState.unlockedFields,
                    onLockedTap = { viewModel.onLockedFieldTapped() },
                    onLongPressUnlock = { viewModel.unlockField(ParameterField.DELAY) },
                    onDraftChange = { viewModel.updateDraft(ParameterField.DELAY, it) },
                    onSave = { viewModel.saveField(ParameterField.DELAY) },
                    onCancel = { viewModel.cancelEdit(ParameterField.DELAY) }
                )
            }

            Spacer(modifier = Modifier.height(26.dp))

            // 5. Bottom Action Button (ZERO)
            Button(
                onClick = { viewModel.sendZero() },
                shape = RoundedCornerShape(14.dp),
                contentPadding = PaddingValues(horizontal = 44.dp, vertical = 14.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = MaterialTheme.colorScheme.primary
                ),
                elevation = ButtonDefaults.buttonElevation(defaultElevation = 3.dp)
            ) {
                Text(
                    text = "ZERO",
                    fontSize = 18.sp,
                    fontWeight = FontWeight.Bold,
                    letterSpacing = 1.5.sp
                )
            }

            Spacer(modifier = Modifier.height(12.dp))
        }
    }
}

@Composable
private fun TopHeaderRow() {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        LogoAvatar(
            resId = R.drawable.logo1,
            contentDescription = "Logo 1"
        )

        Text(
            text = "PostureSense",
            style = MaterialTheme.typography.headlineSmall.copy(
                fontWeight = FontWeight.ExtraBold,
                letterSpacing = 0.4.sp
            ),
            color = MaterialTheme.colorScheme.onSurface
        )

        LogoAvatar(
            resId = R.drawable.logo2,
            contentDescription = "Logo 2"
        )
    }
}

@Composable
private fun LogoAvatar(resId: Int, contentDescription: String) {
    Surface(
        modifier = Modifier.size(48.dp),
        shape = CircleShape,
        color = Color.White,
        border = BorderStroke(1.5.dp, MaterialTheme.colorScheme.outline),
        shadowElevation = 1.dp
    ) {
        Image(
            painter = painterResource(id = resId),
            contentDescription = contentDescription,
            contentScale = ContentScale.Crop,
            modifier = Modifier
                .fillMaxSize()
                .clip(CircleShape)
        )
    }
}

@Composable
private fun BleConnectionBar(
    connectionState: BleConnectionState,
    deviceStatus: DevicePowerStatus,
    onConnectClick: () -> Unit,
    onDisconnectClick: () -> Unit
) {
    val (statusLabel, indicatorColor) = when {
        connectionState == BleConnectionState.DISCONNECTED ->
            "Disconnected" to Color(0xFF94A3B8)
        connectionState == BleConnectionState.SCANNING ->
            "Scanning..." to Color(0xFFF59E0B)
        connectionState == BleConnectionState.CONNECTING ->
            "Connecting..." to Color(0xFFF59E0B)
        connectionState == BleConnectionState.CONNECTED && deviceStatus == DevicePowerStatus.OFF ->
            "Device Sleeping (OFF)" to Color(0xFFF97316)
        else ->
            "Connected" to Color(0xFF16A34A)
    }

    val isActiveOrConnected = connectionState != BleConnectionState.DISCONNECTED

    Surface(
        modifier = Modifier.fillMaxWidth(),
        shape = RoundedCornerShape(14.dp),
        color = Color.White,
        border = BorderStroke(1.dp, MaterialTheme.colorScheme.outline)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 14.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(
                    modifier = Modifier
                        .size(10.dp)
                        .clip(CircleShape)
                        .background(indicatorColor)
                )
                Spacer(modifier = Modifier.width(10.dp))
                Text(
                    text = statusLabel,
                    style = MaterialTheme.typography.bodyMedium.copy(
                        fontWeight = FontWeight.SemiBold
                    ),
                    color = MaterialTheme.colorScheme.onSurface
                )
            }

            FilledTonalButton(
                onClick = if (isActiveOrConnected) onDisconnectClick else onConnectClick,
                shape = RoundedCornerShape(10.dp),
                contentPadding = PaddingValues(horizontal = 16.dp, vertical = 6.dp),
                modifier = Modifier.height(34.dp)
            ) {
                Text(
                    text = if (isActiveOrConnected) "Disconnect" else "Connect",
                    style = MaterialTheme.typography.labelLarge
                )
            }
        }
    }
}

@Composable
private fun PostureAngleGauge(
    signedAngle: Float,
    fwdThreshold: Float,
    bwdThreshold: Float,
    modifier: Modifier = Modifier
) {
    val animatedAngle by animateFloatAsState(
        targetValue = signedAngle.coerceIn(-180f, 180f),
        animationSpec = tween(durationMillis = 160),
        label = "AngleAnimation"
    )

    val safeFwd = fwdThreshold.coerceIn(0f, 180f)
    val safeBwd = bwdThreshold.coerceIn(0f, 180f)

    val optimalRedFill = Color(0xFFE53935).copy(alpha = 0.20f)
    val optimalRedStroke = Color(0xFFD32F2F)
    val currentBlueFill = Color(0xFF1E88E5).copy(alpha = 0.65f)
    val currentBlueStroke = Color(0xFF1565C0)
    val dialBorderColor = Color(0xFF1E293B)

    Box(
        modifier = modifier,
        contentAlignment = Alignment.Center
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val borderStrokePx = 3.dp.toPx()
            val inset = borderStrokePx / 2f
            val diameter = size.minDimension - borderStrokePx
            val radius = diameter / 2f
            val center = Offset(size.width / 2f, size.height / 2f)
            val topLeft = Offset(center.x - radius, center.y - radius)
            val arcSize = Size(diameter, diameter)

            // Base circular dial background
            drawCircle(
                color = Color.White,
                radius = radius,
                center = center
            )

            // Optimal Range (Red translucent wedge + radial boundaries)
            val safeStartAngle = -90f - safeBwd
            val safeSweepAngle = safeBwd + safeFwd

            drawArc(
                color = optimalRedFill,
                startAngle = safeStartAngle,
                sweepAngle = safeSweepAngle,
                useCenter = true,
                topLeft = topLeft,
                size = arcSize
            )

            // Red radial boundary lines for -backThreshold and +forwardThreshold
            val bwdRad = (-90f - safeBwd) * (PI / 180.0)
            val fwdRad = (-90f + safeFwd) * (PI / 180.0)
            val bwdEnd = Offset(
                x = center.x + (radius * cos(bwdRad)).toFloat(),
                y = center.y + (radius * sin(bwdRad)).toFloat()
            )
            val fwdEnd = Offset(
                x = center.x + (radius * cos(fwdRad)).toFloat(),
                y = center.y + (radius * sin(fwdRad)).toFloat()
            )
            drawLine(
                color = optimalRedStroke,
                start = center,
                end = bwdEnd,
                strokeWidth = 2.dp.toPx(),
                cap = StrokeCap.Round
            )
            drawLine(
                color = optimalRedStroke,
                start = center,
                end = fwdEnd,
                strokeWidth = 2.dp.toPx(),
                cap = StrokeCap.Round
            )

            // Current Angle (Blue pie slice sweeping from 12 o'clock)
            if (abs(animatedAngle) > 0.1f) {
                drawArc(
                    color = currentBlueFill,
                    startAngle = -90f,
                    sweepAngle = animatedAngle,
                    useCenter = true,
                    topLeft = topLeft,
                    size = arcSize
                )

                val angleRad = (-90f + animatedAngle) * (PI / 180.0)
                val needleEnd = Offset(
                    x = center.x + (radius * cos(angleRad)).toFloat(),
                    y = center.y + (radius * sin(angleRad)).toFloat()
                )
                drawLine(
                    color = currentBlueStroke,
                    start = center,
                    end = needleEnd,
                    strokeWidth = 2.5.dp.toPx(),
                    cap = StrokeCap.Round
                )
            }

            // 12 o'clock (0°) vertical reference mark
            drawLine(
                color = dialBorderColor.copy(alpha = 0.45f),
                start = Offset(center.x, center.y - radius),
                end = Offset(center.x, center.y - radius + 12.dp.toPx()),
                strokeWidth = 2.dp.toPx(),
                cap = StrokeCap.Round
            )

            // Crisp outer circular border
            drawCircle(
                color = dialBorderColor,
                radius = radius,
                center = center,
                style = Stroke(width = borderStrokePx)
            )
        }

        // Center Live Angle Overlay
        val magnitude = abs(signedAngle).roundToInt()
        val directionLabel = when {
            signedAngle >= 0.5f -> "FWD"
            signedAngle <= -0.5f -> "BWD"
            else -> ""
        }

        Surface(
            shape = CircleShape,
            color = Color.White.copy(alpha = 0.88f),
            border = BorderStroke(1.dp, Color(0xFFE2E8F0)),
            modifier = Modifier.size(96.dp)
        ) {
            Column(
                modifier = Modifier.fillMaxSize(),
                verticalArrangement = Arrangement.Center,
                horizontalAlignment = Alignment.CenterHorizontally
            ) {
                Text(
                    text = "${magnitude}°",
                    fontSize = 32.sp,
                    fontWeight = FontWeight.ExtraBold,
                    color = MaterialTheme.colorScheme.onSurface,
                    lineHeight = 34.sp
                )
                if (directionLabel.isNotEmpty()) {
                    Text(
                        text = directionLabel,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.sp,
                        color = MaterialTheme.colorScheme.primary
                    )
                }
            }
        }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun LockableParameterRow(
    label: String,
    unit: String,
    valueText: String,
    draftText: String,
    isUnlocked: Boolean,
    onLockedTap: () -> Unit,
    onLongPressUnlock: () -> Unit,
    onDraftChange: (String) -> Unit,
    onSave: () -> Unit,
    onCancel: () -> Unit
) {
    val haptic = LocalHapticFeedback.current
    val focusRequester = remember { FocusRequester() }

    LaunchedEffect(isUnlocked) {
        if (isUnlocked) {
            focusRequester.requestFocus()
        }
    }

    val containerBorderColor = if (isUnlocked) {
        MaterialTheme.colorScheme.primary
    } else {
        MaterialTheme.colorScheme.outline
    }

    Surface(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .then(
                if (!isUnlocked) {
                    Modifier.combinedClickable(
                        onClick = onLockedTap,
                        onLongClick = {
                            haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                            onLongPressUnlock()
                        }
                    )
                } else {
                    Modifier
                }
            ),
        shape = RoundedCornerShape(14.dp),
        color = Color.White,
        border = BorderStroke(if (isUnlocked) 1.5.dp else 1.dp, containerBorderColor)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 16.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            // Left: Parameter label & lock indicator
            Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(
                    imageVector = if (isUnlocked) Icons.Default.LockOpen else Icons.Default.Lock,
                    contentDescription = if (isUnlocked) "Unlocked" else "Locked",
                    tint = if (isUnlocked) {
                        MaterialTheme.colorScheme.primary
                    } else {
                        MaterialTheme.colorScheme.onSurfaceVariant
                    },
                    modifier = Modifier.size(18.dp)
                )
                Spacer(modifier = Modifier.width(10.dp))
                Text(
                    text = label,
                    style = MaterialTheme.typography.titleMedium.copy(
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.8.sp
                    ),
                    color = MaterialTheme.colorScheme.onSurface
                )
            }

            // Right: Boxed numeric display or editable input + Save/Cancel
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(
                    modifier = Modifier
                        .width(88.dp)
                        .height(40.dp)
                        .clip(RoundedCornerShape(8.dp))
                        .background(
                            if (isUnlocked) Color(0xFFEFF6FF) else Color(0xFFF1F5F9)
                        )
                        .border(
                            width = 1.dp,
                            color = if (isUnlocked) {
                                MaterialTheme.colorScheme.primary
                            } else {
                                MaterialTheme.colorScheme.outline
                            },
                            shape = RoundedCornerShape(8.dp)
                        )
                        .padding(horizontal = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    if (isUnlocked) {
                        BasicTextField(
                            value = draftText,
                            onValueChange = onDraftChange,
                            singleLine = true,
                            textStyle = TextStyle(
                                fontSize = 18.sp,
                                fontWeight = FontWeight.Bold,
                                color = MaterialTheme.colorScheme.onSurface,
                                textAlign = TextAlign.Center
                            ),
                            cursorBrush = SolidColor(MaterialTheme.colorScheme.primary),
                            keyboardOptions = KeyboardOptions(
                                keyboardType = KeyboardType.Decimal,
                                imeAction = ImeAction.Done
                            ),
                            keyboardActions = KeyboardActions(
                                onDone = { onSave() }
                            ),
                            modifier = Modifier
                                .fillMaxWidth()
                                .focusRequester(focusRequester)
                        )
                    } else {
                        Text(
                            text = valueText,
                            fontSize = 18.sp,
                            fontWeight = FontWeight.Bold,
                            color = MaterialTheme.colorScheme.onSurface,
                            textAlign = TextAlign.Center
                        )
                    }
                }

                Spacer(modifier = Modifier.width(6.dp))

                Text(
                    text = unit,
                    style = MaterialTheme.typography.titleMedium.copy(
                        fontWeight = FontWeight.SemiBold
                    ),
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.width(16.dp)
                )

                if (isUnlocked) {
                    IconButton(
                        onClick = onSave,
                        modifier = Modifier.size(34.dp)
                    ) {
                        Icon(
                            imageVector = Icons.Default.Check,
                            contentDescription = "Save $label",
                            tint = Color(0xFF16A34A)
                        )
                    }
                    IconButton(
                        onClick = onCancel,
                        modifier = Modifier.size(34.dp)
                    ) {
                        Icon(
                            imageVector = Icons.Default.Close,
                            contentDescription = "Cancel $label edit",
                            tint = Color(0xFFDC2626)
                        )
                    }
                }
            }
        }
    }
}