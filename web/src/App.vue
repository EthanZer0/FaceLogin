<script setup lang="ts">
import {
  ref,
  computed,
  watch,
  nextTick,
  onMounted,
  onBeforeUnmount,
} from "vue";
import {
  LatestImageRenderer,
  decodePreviewImage,
  previewPlaceholderKey,
  legacyJpegUrl,
  previewPollDelay,
} from "./preview-renderer";
import { PreviewOverlay } from "./preview-overlay";
import { PreviewLatency } from "./preview-latency";
import { trackingOverlay } from "./tracking-overlay";
import UiIcon from "./components/UiIcon.vue";
import UiButton from "./components/UiButton.vue";
import UiSelect from "./components/UiSelect.vue";
import UiSwitch from "./components/UiSwitch.vue";
import UiHelp from "./components/UiHelp.vue";
import UiDialog from "./components/UiDialog.vue";
import { call, onSessionInvalidated } from "./bridge";
import { translate } from "./i18n";
import { useAutoDismiss } from "./auto-dismiss";
import { deploymentStatusKey, type DeploymentStatus } from "./deployment-state";
import { mergeSettingsDraft, validFaceName, isErrorEvent } from "./ui-state";
type Page = "enroll" | "faces" | "settings" | "diagnostics";
const settingsOnly =
  new URLSearchParams(location.search).get("mode") === "admin";
const pages: Page[] = settingsOnly
  ? ["settings", "diagnostics"]
  : ["enroll", "faces", "settings", "diagnostics"];
const page = ref<Page>(settingsOnly ? "settings" : "enroll"),
  busy = ref(false),
  error = ref(""),
  notice = ref("");
const notification = useAutoDismiss(
  computed(() => error.value || notice.value),
  computed(() => !!error.value),
  () => {
    error.value = notice.value = "";
  },
);
const deploymentPending = ref(false),
  deploymentState = ref<DeploymentStatus | null>(null);
const recoveryDone = ref(false),
  recoveryPending = ref(false);
const language = ref(localStorage.getItem("facelogin.language") || "auto");
const resolvedLanguage = computed(() =>
  language.value === "auto"
    ? navigator.language.startsWith("zh")
      ? "zh-CN"
      : navigator.language.startsWith("ko")
        ? "ko-KR"
        : "en-US"
    : language.value,
);
const t = (key: string) => translate(resolvedLanguage.value, key);
watch(language, (value) => localStorage.setItem("facelogin.language", value));
const info = ref<any>({ version: "3.0.0-dev", admin: false }),
  health = ref<any>(null),
  faces = ref<any[]>([]),
  cameras = ref<any[]>([]);
const settings = ref<any>({
  model: "buffalo_l",
  camera: "",
  rotation: 0,
  liveness: "none",
  coldBootAuto: true,
  language: "auto",
});
const savedSettings = ref(""),
  dirty = computed(
    () =>
      savedSettings.value !== "" &&
      JSON.stringify(settings.value) !== savedSettings.value,
  );
const model = ref("buffalo_l"),
  logs = ref<any[]>([]),
  logFilter = ref("all"),
  diagnostic = ref<any>(null);
const filteredLogs = computed(() =>
  logs.value.filter(
    (item) => logFilter.value !== "errors" || isErrorEvent(item),
  ),
);
const session = ref(""),
  frame = ref<any>({ state: "idle" }),
  image = ref(""),
  label = ref("");
let timer: ReturnType<typeof setTimeout> | undefined,
  generation = 0,
  lastSequence = -1;
const running = computed(() =>
  ["preparing", "preview", "capturing"].includes(frame.value.state),
);
const cameraName = computed(() =>
  settings.value.camera
    ? cameras.value.find((c) => c.id === settings.value.camera)?.name ||
      t("ui.deviceDisconnected")
    : cameras.value[0]?.name || t("camera.default"),
);
const currentUser = computed(
  () => health.value?.identity?.username || t("account.current"),
);
const compatibleCount = computed(
  () => faces.value.filter((f) => f.compatible).length,
);
const modal = ref<any>(null),
  dialogOpen = ref(false),
  nameInput = ref<HTMLInputElement>(),
  editName = ref(""),
  modalBusy = ref(false),
  modalError = ref("");
let modalOpener: HTMLElement | null = null;
watch(editName, () => {
  modalError.value = "";
});
function displayDate(value: number) {
  return value
    ? new Date(value * 1000).toLocaleDateString(resolvedLanguage.value)
    : t("ui.noDate");
}
function showError(reason: unknown) {
  const key = reason instanceof Error ? reason.message : String(reason);
  if (key === "credential.cancelled" || key === "model.importCancelled") {
    notice.value = t(key);
    return;
  }
  if (key.startsWith("service.")) health.value = null;
  error.value = t(key);
}
async function run(task: () => Promise<void>) {
  if (busy.value) return;
  busy.value = true;
  error.value = "";
  notice.value = "";
  try {
    await task();
  } catch (reason) {
    showError(reason);
  } finally {
    busy.value = false;
  }
}
async function refresh(preserveDraft = false) {
  const draft = preserveDraft && dirty.value ? { ...settings.value } : null;
  const saved = savedSettings.value ? JSON.parse(savedSettings.value) : {};
  const selectedModel = model.value;
  const result = await call<any>("faces");
  faces.value = result.faces;
  settings.value = draft
    ? mergeSettingsDraft(saved, draft, result.settings)
    : result.settings;
  savedSettings.value = JSON.stringify(result.settings);
  model.value = preserveDraft ? selectedModel : result.settings.model;
  health.value = await call("health");
}
async function refreshCameras() {
  cameras.value = (await call<any>("cameras")).cameras;
}
const cameraRefreshing = ref(false);
async function refreshCameraList() {
  if (busy.value || cameraRefreshing.value) return;
  cameraRefreshing.value = true;
  try {
    await refreshCameras();
  } catch (reason) {
    showError(reason);
  } finally {
    cameraRefreshing.value = false;
  }
}
const previewError = ref("");
const renderedFrame = ref<any>({});
const previewOverlay = new PreviewOverlay();
const previewLatency = new PreviewLatency();
const overlaySlow = ref(false);
let overlayAnimation = 0;
function markers(metadata: any) {
  const now = performance.now();
  const tracked = trackingOverlay(
    metadata.tracking,
    metadata.receivedAt,
    now,
    metadata.frameId,
    metadata.width,
    metadata.height,
  );
  if (tracked) {
    if (tracked.boxes.length)
      previewLatency.present(metadata.tracking.analysisFrameId, now);
    return tracked;
  }
  const result = previewOverlay.sample(
    now,
    metadata.frameId || 0,
    metadata.width || 0,
    metadata.height || 0,
  );
  previewLatency.present(previewOverlay.presentedFrameId, now);
  return result;
}
function animateOverlay() {
  const current = renderedFrame.value;
  renderedFrame.value = {
    ...current,
    ...markers(current),
  };
  overlayAnimation = requestAnimationFrame(animateOverlay);
}
function resetOverlay() {
  cancelAnimationFrame(overlayAnimation);
  overlayAnimation = 0;
  previewOverlay.reset();
  previewLatency.reset();
  overlaySlow.value = false;
}
let lastRenderedId = -1,
  displayFps = 0;
let renderedCount = 0,
  renderedStart = performance.now();
const previewRenderer = new LatestImageRenderer<any>(
  decodePreviewImage,
  (url, metadata) => {
    if (previewError.value && error.value === previewError.value)
      error.value = "";
    previewError.value = "";
    image.value = url;
    // Image decoding must not roll the independently updated analysis back.
    renderedFrame.value = {
      ...metadata,
      ...markers(metadata),
    };
    if (!overlayAnimation) animateOverlay();
    if (lastRenderedId !== metadata.frameId) {
      ++renderedCount;
      lastRenderedId = metadata.frameId;
    }
    const seconds = (performance.now() - renderedStart) / 1000;
    if (seconds > 0.5) displayFps = Math.min(240, renderedCount / seconds);
    if (metadata.performance) metadata.performance.displayFps = displayFps;
  },
  () => {
    if (!previewError.value) {
      image.value = "";
      renderedFrame.value = {};
      resetOverlay();
      previewError.value = t("camera.previewDecodeFailed");
      showError(new Error("camera.previewDecodeFailed"));
    }
  },
);
function setImage(source?: string, metadata: any = {}) {
  if (!source) {
    previewRenderer.reset();
    previewError.value = "";
    resetOverlay();
    image.value = "";
    renderedFrame.value = {};
    renderedCount = 0;
    lastRenderedId = -1;
    displayFps = 0;
    renderedStart = performance.now();
    return;
  }
  if (!source.startsWith("data:image/jpeg;base64,") || source.length > 200024) {
    previewError.value = t("camera.previewDecodeFailed");
    showError(new Error("camera.previewDecodeFailed"));
    return;
  }
  previewRenderer.push(source, { ...metadata, receivedAt: performance.now() });
}
async function stopPreview(discard = true) {
  ++generation;
  clearTimeout(timer);
  const token = session.value;
  session.value = "";
  try {
    if (token)
      await call("previewCancel", {
        token,
        previewLatency: previewLatency.summary(),
      });
  } finally {
    if (discard) {
      frame.value = { state: "idle" };
      setImage();
      label.value = "";
    }
  }
}
async function poll(epoch: number) {
  if (epoch !== generation || !session.value) return;
  if (busy.value) {
    timer = setTimeout(() => poll(epoch), 250);
    return;
  }
  try {
    const started = performance.now();
    let dispatched = started;
    const result = await call<any>(
      "previewPoll",
      {
        token: session.value,
        afterSequence: lastSequence,
        displayFps,
        previewLatency: previewLatency.summary(),
      },
      () => {
        dispatched = performance.now();
      },
    );
    const received = performance.now();
    if (epoch !== generation) return;
    if (result.sequence !== lastSequence) {
      lastSequence = result.sequence;
      frame.value = result;
      previewLatency.frame(result, received - dispatched);
      if (result.tracking) result.tracking.sourceAgeMs += received - dispatched;
      previewLatency.receive(result, started, dispatched, received);
      const previewUrl =
        result.previewUrl ||
        (result.preview ? legacyJpegUrl(result.preview) : undefined);
      previewOverlay.update(
        {
          ...result,
          overlayAgeMs: (result.overlayAgeMs ?? 10000) + received - dispatched,
        },
        performance.now(),
      );
      overlaySlow.value = previewOverlay.slow;
      if (previewUrl && result.frameId !== lastRenderedId)
        setImage(previewUrl, {
          ...result,
          overlayAgeMs: (result.overlayAgeMs ?? 10000) + received - dispatched,
        });
    }
    if (result.state === "failed" || result.state === "cancelled") {
      setImage();
      showError(new Error(result.status));
      return;
    }
    if (result.state === "ready") {
      notice.value = t("ui.captureReady");
      return;
    }
    timer = setTimeout(
      () => poll(epoch),
      previewPollDelay(started, performance.now()),
    );
  } catch (reason) {
    if (epoch === generation) {
      frame.value = { state: "failed" };
      setImage();
      showError(reason);
    }
  }
}
async function startPreview() {
  await stopPreview();
  const result = await call<any>("previewStart", {
    previewFormat: "jpeg-base64-v1",
  });
  session.value = result.token;
  frame.value = { state: "preparing", status: "camera.warming" };
  lastSequence = -1;
  timer = setTimeout(() => poll(generation), 100);
}
async function capture() {
  await call("previewCapture", { token: session.value });
  frame.value.state = "capturing";
}
async function commit() {
  await call("commit", {
    nonce: frame.value.nonce,
    label: label.value.trim() || t("face.default"),
  });
  await stopPreview();
  await refresh();
  notice.value = t("ui.savedTest");
}
async function navigate(target: Page) {
  if (target === page.value) return;
  if (dirty.value && page.value === "settings") {
    await openModal("discard", { target });
    return;
  }
  if (frame.value.state === "ready") {
    await openModal("discardCapture", { target });
    return;
  }
  await changePage(target);
}
async function changePage(target: Page) {
  await run(async () => {
    await stopPreview();
    page.value = target;
    error.value = "";
  });
}
async function openModal(kind: string, data: any = {}) {
  if (busy.value || modal.value) return;
  modalOpener =
    document.activeElement instanceof HTMLElement
      ? document.activeElement
      : null;
  modalError.value = "";
  modal.value = { kind, ...data };
  editName.value = data.face?.label || "";
  await nextTick();
  dialogOpen.value = true;
}
function focusModal() {
  if (modal.value?.kind === "rename") {
    nameInput.value?.focus();
    nameInput.value?.select();
  }
}
function dismiss() {
  if (modalBusy.value) return;
  dialogOpen.value = false;
}
function finishDismiss() {
  modal.value = null;
  modalError.value = "";
  modalOpener?.focus();
}
const cameraOptions = computed(() => [
  { value: "", label: t("camera.default") },
  ...cameras.value.map((c) => ({ value: c.id, label: c.name })),
  ...(settings.value.camera &&
  !cameras.value.some((c) => c.id === settings.value.camera)
    ? [{ value: settings.value.camera, label: t("ui.deviceDisconnected") }]
    : []),
]);
const rotationOptions = [0, 90, 180, 270].map((value) => ({
  value,
  label: `${value}°`,
}));
const livenessOptions = computed(() =>
  ["none", "blink", "antispoof"].map((value) => ({
    value,
    label: t("liveness." + value),
  })),
);
const languageOptions = computed(() => [
  { value: "auto", label: t("ui.followSystem") },
  { value: "zh-CN", label: "简体中文" },
  { value: "en-US", label: "English" },
  { value: "ko-KR", label: "한국어" },
]);
const statusText = computed(
  () =>
    previewError.value ||
    t(
      frame.value.state === "ready"
        ? "ui.captureReady"
        : overlaySlow.value &&
            frame.value.state === "preview" &&
            ["enrollment.previewReady", "vision.noFace"].includes(
              frame.value.status,
            )
          ? "ui.previewAnalysisSlow"
          : frame.value.status || "ui.positionGuidance",
    ),
);
const modalTitle = computed(() =>
  modal.value?.kind === "about"
    ? t("ui.about")
    : t("ui.modal." + modal.value?.kind),
);
async function readDeploymentStatus() {
  const wasPending = recoveryPending.value || deploymentPending.value;
  const status = await call<DeploymentStatus>("deploymentStatus");
  deploymentState.value = status;
  recoveryPending.value =
    !!status.operationPending && status.operation === "recover";
  deploymentPending.value =
    !!status.operationPending && status.operation === "deploy";
  if (status.enabled) recoveryDone.value = false;
  if (wasPending && !status.operationPending) {
    if (["deploy", "recover"].includes(modal.value?.kind))
      modalError.value = "";
    notice.value = t("deployment.finished");
  }
}
let maintenanceTimer: ReturnType<typeof setTimeout> | undefined;
let maintenanceDisposed = false;
function scheduleMaintenanceCheck() {
  if (maintenanceDisposed) return;
  clearTimeout(maintenanceTimer);
  if (!recoveryPending.value && !deploymentPending.value) return;
  maintenanceTimer = setTimeout(async () => {
    try {
      await readDeploymentStatus();
    } catch {}
    scheduleMaintenanceCheck();
  }, 1500);
}
watch([recoveryPending, deploymentPending], scheduleMaintenanceCheck);
onBeforeUnmount(() => {
  maintenanceDisposed = true;
  clearTimeout(maintenanceTimer);
});
const deploymentStatusText = computed(() =>
  deploymentStatusKey(deploymentState.value),
);
async function confirmModal() {
  if (busy.value || modalBusy.value || !modal.value || !dialogOpen.value)
    return;
  const item = modal.value;
  if (
    ["recover", "deploy"].includes(item.kind) &&
    (recoveryPending.value || deploymentPending.value)
  )
    return;
  if (item.kind === "rename" && editName.value.trim() === item.face.label)
    return;
  if (item.kind === "rename" && !validFaceName(editName.value)) {
    modalError.value = t("face.invalidName");
    nameInput.value?.focus();
    return;
  }
  busy.value = modalBusy.value = true;
  modalError.value = error.value = notice.value = "";
  let completed = false;
  try {
    if (item.kind === "rename")
      await call("rename", { id: item.face.id, label: editName.value.trim() });
    if (item.kind === "delete") await call("delete", { id: item.face.id });
    if (item.kind === "model") await call("activate", { model: model.value });
    if (item.kind === "deploy") {
      await call("deploy", { confirmed: true });
      completed = true;
      recoveryDone.value = false;
      notice.value = t("deployment.success");
      await readDeploymentStatus();
      await refresh(true);
      return;
    }
    if (item.kind === "recover") {
      await call("recover", { confirmed: true });
      recoveryDone.value = true;
      health.value = diagnostic.value = null;
      logs.value = [];
      notice.value = t("recovery.success");
      completed = true;
      await readDeploymentStatus();
      return;
    }
    if (item.kind === "discard" || item.kind === "discardCapture") {
      await stopPreview();
      if (item.kind === "discard")
        settings.value = JSON.parse(savedSettings.value);
      page.value = item.target;
      completed = true;
    } else {
      // Mutation has succeeded. A refresh failure must not offer a duplicate submission.
      completed = true;
      await refresh(item.kind === "model");
      notice.value = t("status.saved");
    }
  } catch (reason) {
    const failure = reason instanceof Error ? reason.message : String(reason);
    if (
      ["recover", "deploy"].includes(item.kind) &&
      ["recovery.timeout", "deployment.timeout", "ipc.timeout"].includes(
        failure,
      )
    ) {
      if (item.kind === "deploy") deploymentPending.value = true;
      else recoveryPending.value = true;
    }
    if (completed) showError(reason);
    else
      modalError.value = t(
        ["recover", "deploy"].includes(item.kind) && failure === "ipc.timeout"
          ? item.kind === "deploy"
            ? "deployment.timeout"
            : "recovery.timeout"
          : failure,
      );
  } finally {
    if (["recover", "deploy"].includes(item.kind)) {
      try {
        await readDeploymentStatus();
      } catch {}
    }
    busy.value = modalBusy.value = false;
    if (completed) dismiss();
  }
}
async function importModel() {
  await call("importModel");
  await refresh(true);
  notice.value = t("status.saved");
}
async function saveSettings() {
  await call("settings", settings.value);
  savedSettings.value = JSON.stringify(settings.value);
  notice.value = t("status.saved");
}
async function loadDiagnostics() {
  await readDeploymentStatus();
  diagnostic.value = await call("diagnostics");
  logs.value = [...(diagnostic.value.events || [])].reverse();
  health.value = await call("health");
}
function eventTitle(event: string) {
  const key = "ui.event." + event;
  const value = t(key);
  return value === key ? event : value;
}
function exportDiagnostics() {
  if (!diagnostic.value) return;
  const data = {
    ...diagnostic.value,
    identity: {
      kind: diagnostic.value.identity?.kind,
      verified: diagnostic.value.identity?.verified,
    },
    cameras: diagnostic.value.cameras?.map((c: any) => ({ name: c.name })),
  };
  const url = URL.createObjectURL(
    new Blob([JSON.stringify(data, null, 2)], { type: "application/json" }),
  );
  const link = document.createElement("a");
  link.href = url;
  link.download = "FaceLogin3-diagnostics.json";
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
onMounted(() =>
  run(async () => {
    info.value = await call("info");
    try {
      await readDeploymentStatus();
    } catch {}
    await refresh();
    await refreshCameras();
  }),
);
const removeSessionListener = onSessionInvalidated(() => {
  ++generation;
  clearTimeout(timer);
  session.value = "";
  frame.value = { state: "idle" };
  setImage();
  label.value = "";
  notice.value = t("enrollment.sessionChanged");
});
onBeforeUnmount(() => {
  notification.dispose();
  removeSessionListener();
  ++generation;
  clearTimeout(timer);
  setImage();
  if (session.value)
    void call("previewCancel", { token: session.value }).catch(() => {});
});
</script>
<template>
  <div class="instrument">
    <header class="nameplate">
      <UiIcon name="brand" :size="32" class="brand-symbol" />
      <h1>FaceLogin <span>Console</span></h1>
      <UiButton
        variant="ghost"
        class="version"
        :disabled="busy"
        :aria-label="t('ui.about')"
        @click="openModal('about')"
        >{{ info.version }}<UiIcon name="info" :size="16"
      /></UiButton>
    </header>
    <nav class="tabs" :aria-label="t('ui.navigation')">
      <button
        v-for="item in pages"
        :key="item"
        type="button"
        :class="{ active: page === item }"
        :aria-current="page === item ? 'page' : undefined"
        :disabled="busy"
        @click="navigate(item)"
      >
        {{ t("ui.nav." + item)
        }}<span v-if="item === 'faces' && faces.length" class="tab-count">{{
          faces.length
        }}</span>
      </button>
      <span class="service-indicator" role="status"
        ><UiIcon v-if="busy" name="spinner" :size="14" /><i
          v-else
          :class="{ on: health }"
        /><span>{{
          t(busy ? "status.working" : health ? "ui.connected" : "ui.offline")
        }}</span></span
      >
    </nav>
    <Transition name="notice"
      ><div
        v-if="error || notice"
        class="notification"
        :class="{ error: !!error }"
        :role="error ? 'alert' : 'status'"
        @mouseenter="notification.setHovered(true)"
        @mouseleave="notification.setHovered(false)"
      >
        <UiIcon :name="error ? 'warning' : 'check'" /><span>{{
          error || notice
        }}</span
        ><UiButton
          variant="ghost"
          :disabled="busy"
          @click="openModal('message', { message: error || notice })"
          >{{ t("ui.details") }}</UiButton
        ><UiButton
          variant="ghost"
          icon="close"
          :aria-label="t('ui.close')"
          @click="
            error = '';
            notice = '';
          "
        /></div
    ></Transition>
    <main class="page-host">
      <Transition name="page" mode="out-in">
        <section
          :key="page"
          class="page"
          :class="'page-' + page"
          :aria-labelledby="page + '-title'"
        >
          <template v-if="page === 'enroll'">
            <div class="section-heading">
              <h2 id="enroll-title">{{ t("ui.enrollTitle") }}</h2>
              <span class="account-chip">{{ currentUser }}</span>
            </div>
            <div class="device-line">
              <span :title="cameraName">{{ cameraName }}</span
              ><span>{{
                t(
                  settings.model === "antelopev2"
                    ? "ui.modelAccurate"
                    : "ui.modelStandard",
                )
              }}</span>
            </div>
            <div class="viewfinder" :class="{ live: !!image }">
              <img v-if="image" :src="image" :alt="t('enrollment.preview')" />
              <svg
                v-if="image && renderedFrame.width && renderedFrame.height"
                class="overlay"
                :viewBox="`0 0 ${renderedFrame.width} ${renderedFrame.height}`"
                preserveAspectRatio="xMidYMid meet"
                aria-hidden="true"
              >
                <rect
                  v-for="(box, index) in renderedFrame.boxes || []"
                  :key="index"
                  :x="box[0]"
                  :y="box[1]"
                  :width="box[2]"
                  :height="box[3]"
                />
                <circle
                  v-for="(point, index) in renderedFrame.landmarks || []"
                  :key="'p' + index"
                  :cx="point[0]"
                  :cy="point[1]"
                  r="3"
                />
              </svg>
              <Transition name="preview"
                ><div v-if="!image" class="viewfinder-placeholder">
                  <UiIcon name="brand" :size="88" class="preview-brand" />
                  <p>
                    {{ t(previewPlaceholderKey(frame.state, !!previewError)) }}
                  </p>
                  <span>{{
                    t(session ? "ui.previewWaiting" : "ui.previewPrivacy")
                  }}</span>
                </div></Transition
              >
              <Transition name="popover"
                ><div
                  v-if="frame.state === 'preparing'"
                  class="preview-loading"
                >
                  <UiIcon name="spinner" :size="18" /><span>{{
                    t(frame.status || "ui.preparing")
                  }}</span>
                </div></Transition
              >
              <span v-if="image" class="viewport-label"
                ><i :class="{ on: running }" />{{
                  t(frame.state === "ready" ? "ui.captureReady" : "ui.live")
                }}</span
              >
            </div>
            <div class="capture-status" aria-live="polite">
              <i
                class="status-pip"
                :class="{
                  on:
                    !previewError &&
                    (frame.state === 'ready' ||
                      frame.status === 'vision.ready'),
                }"
              /><span class="status-message">{{ statusText }}</span
              ><UiHelp :text="statusText" :label="t('ui.details')" /><span
                class="capture-metrics"
                ><span v-if="frame.width"
                  >{{ frame.width }} × {{ frame.height }}</span
                ><span
                  >{{ frame.accepted || 0 }} / {{ frame.target || 2 }}</span
                ></span
              >
            </div>
            <div v-if="frame.state === 'ready'" class="review-panel">
              <div class="name-field">
                <input
                  id="face-label"
                  v-model="label"
                  maxlength="80"
                  :aria-label="t('face.label')"
                  :placeholder="t('ui.labelExample')"
                  :disabled="busy"
                  @keydown.enter.prevent="!busy && run(commit)"
                /><UiHelp
                  :text="t('ui.passwordNative')"
                  :label="t('ui.help')"
                />
              </div>
              <UiButton
                :disabled="busy"
                icon="refresh"
                @click="run(startPreview)"
                >{{ t("ui.retake") }}</UiButton
              ><UiButton
                variant="primary"
                :disabled="busy"
                @click="run(commit)"
                >{{ t("action.verifySave") }}</UiButton
              >
            </div>
            <div v-else class="capture-actions">
              <UiButton
                v-if="running"
                :disabled="busy"
                icon="stop"
                @click="run(() => stopPreview())"
                >{{ t("ui.stopCamera") }}</UiButton
              >
              <UiButton
                v-if="!running"
                variant="primary"
                icon="camera"
                :disabled="busy || !health?.modelReady || faces.length >= 10"
                @click="run(startPreview)"
                >{{
                  t(frame.state === "failed" ? "ui.retry" : "ui.openCamera")
                }}</UiButton
              >
              <UiButton
                v-else
                variant="primary"
                icon="camera"
                :disabled="
                  busy || frame.state !== 'preview' || !image || !!previewError
                "
                @click="run(capture)"
                >{{ t("ui.startCapture") }}</UiButton
              >
              <UiHelp
                v-if="faces.length >= 10"
                :text="t('ui.profileLimit')"
                :label="t('ui.details')"
              />
              <UiButton
                v-if="!health?.modelReady"
                variant="ghost"
                :disabled="busy"
                @click="
                  health
                    ? navigate('settings')
                    : run(async () => {
                        await refresh();
                        await refreshCameras();
                      })
                "
                >{{
                  t(health ? "ui.configureModel" : "ui.reconnect")
                }}</UiButton
              >
              <UiHelp
                v-if="!health?.modelReady"
                :text="t(health ? 'ui.modelNeeded' : 'service.unavailable')"
                :label="t('ui.details')"
              />
            </div>
          </template>
          <template v-else-if="page === 'faces'">
            <div class="section-heading">
              <h2 id="faces-title">{{ t("ui.facesTitle") }}</h2>
              <span class="count-badge">{{ faces.length }} / 10</span>
            </div>
            <div class="scroll-content">
              <div class="library-summary">
                <div>
                  <span>{{ t("account.current") }}</span
                  ><strong>{{ currentUser }}</strong>
                </div>
                <div>
                  <span>{{ t("ui.usableProfiles") }}</span
                  ><strong>{{ compatibleCount }} / {{ faces.length }}</strong>
                </div>
                <UiButton
                  variant="primary"
                  icon="plus"
                  :disabled="busy || faces.length >= 10"
                  @click="navigate('enroll')"
                  >{{ t("action.enroll") }}</UiButton
                >
              </div>
              <div v-if="!faces.length" class="empty-state">
                <UiIcon name="brand" :size="48" />
                <h3>{{ t("ui.noProfiles") }}</h3>
                <p>{{ t("face.empty") }}</p>
                <UiButton
                  variant="primary"
                  icon="plus"
                  @click="navigate('enroll')"
                  >{{ t("ui.enrollFirst") }}</UiButton
                >
              </div>
              <div v-else class="face-list">
                <article
                  v-for="(face, index) in faces"
                  :key="face.id"
                  class="face-row"
                >
                  <span class="face-index">{{
                    String(index + 1).padStart(2, "0")
                  }}</span>
                  <div class="face-information">
                    <h3>{{ face.label }}</h3>
                    <p>
                      <span
                        :class="
                          face.compatible ? 'state-good' : 'state-warning'
                        "
                        >{{
                          t(
                            face.compatible
                              ? "face.compatible"
                              : "face.reenroll",
                          )
                        }}</span
                      ><span class="separator">·</span
                      >{{ displayDate(face.createdAt) }}
                    </p>
                  </div>
                  <UiButton
                    variant="ghost"
                    icon="edit"
                    :disabled="busy"
                    @click="openModal('rename', { face })"
                    >{{ t("ui.rename") }}</UiButton
                  ><UiButton
                    variant="ghost"
                    class="danger-text"
                    icon="trash"
                    :disabled="busy"
                    @click="openModal('delete', { face })"
                    >{{ t("action.delete") }}</UiButton
                  >
                </article>
              </div>
              <div class="credential-row">
                <div class="setting-label">
                  <h3>{{ t("ui.credentialTitle") }}</h3>
                  <UiHelp
                    :text="t('ui.credentialHelp')"
                    :label="t('ui.help')"
                  />
                </div>
                <UiButton
                  :disabled="busy"
                  @click="
                    run(async () => {
                      await call('password');
                      notice = t('status.saved');
                    })
                  "
                  >{{ t("ui.updatePassword") }}</UiButton
                >
              </div>
            </div>
          </template>
          <template v-else-if="page === 'settings'">
            <div class="section-heading">
              <h2 id="settings-title">{{ t("ui.settingsTitle") }}</h2>
              <span class="badge">{{
                t(info.admin ? "ui.admin" : "ui.personal")
              }}</span>
            </div>
            <div class="scroll-content settings-content">
              <div v-if="!info.admin" class="permission-note">
                <span>{{ t("settings.admin") }}</span
                ><UiButton
                  :disabled="busy"
                  icon="external"
                  @click="
                    run(async () => {
                      await call('admin');
                    })
                  "
                  >{{ t("ui.openAdmin") }}</UiButton
                >
              </div>
              <section
                class="settings-group"
                :aria-label="t('settings.camera')"
              >
                <h3>{{ t("settings.camera") }}</h3>
                <div class="setting-row">
                  <div class="setting-label">
                    <label for="camera">{{ t("ui.cameraDevice") }}</label
                    ><UiHelp :text="t('ui.cameraHelp')" :label="t('ui.help')" />
                  </div>
                  <div class="inline-field">
                    <UiSelect
                      id="camera"
                      v-model="settings.camera"
                      :options="cameraOptions"
                      :label="t('ui.cameraDevice')"
                      :disabled="busy || cameraRefreshing || !info.admin"
                    /><UiButton
                      icon="refresh"
                      :aria-label="t('ui.refreshDevices')"
                      :loading="cameraRefreshing"
                      :disabled="busy || !info.admin"
                      @click="refreshCameraList"
                    />
                  </div>
                </div>
                <div class="setting-row">
                  <div class="setting-label">
                    <label for="rotation">{{ t("camera.rotation") }}</label
                    ><UiHelp
                      :text="t('ui.rotationHelp')"
                      :label="t('ui.help')"
                    />
                  </div>
                  <UiSelect
                    id="rotation"
                    v-model="settings.rotation"
                    :options="rotationOptions"
                    :label="t('camera.rotation')"
                    :disabled="busy || !info.admin"
                  />
                </div>
              </section>
              <section class="settings-group" :aria-label="t('model.title')">
                <div class="setting-label group-heading">
                  <h3>{{ t("model.title") }}</h3>
                  <UiHelp
                    :text="t('model.switchWarning')"
                    :label="t('ui.help')"
                  />
                </div>
                <div class="model-options">
                  <label
                    v-for="id in ['buffalo_l', 'antelopev2']"
                    :key="id"
                    class="model-option"
                    :class="{
                      selected: model === id,
                      disabled: busy || !info.admin,
                    }"
                    ><input
                      v-model="model"
                      type="radio"
                      :value="id"
                      name="model"
                      :disabled="busy || !info.admin"
                    /><span
                      ><strong>{{
                        t(
                          id === "buffalo_l"
                            ? "ui.modelStandard"
                            : "ui.modelAccurate",
                        )
                      }}</strong
                      ><small
                        >{{ id }} ·
                        {{
                          id === "buffalo_l" ? "ResNet50" : "ResNet100"
                        }}</small
                      ></span
                    ><span
                      v-if="health?.model === id && health?.modelReady"
                      class="model-active"
                      ><UiIcon name="check" :size="14" />{{
                        t("ui.activeModel")
                      }}</span
                    ></label
                  >
                </div>
                <div class="actions">
                  <UiButton
                    icon="external"
                    :disabled="busy || !info.admin"
                    @click="run(importModel)"
                    >{{ t("ui.importModel") }}</UiButton
                  ><UiButton
                    :disabled="
                      busy ||
                      !info.admin ||
                      (model === health?.model && health?.modelReady)
                    "
                    @click="openModal('model')"
                    >{{ t("action.activate") }}</UiButton
                  >
                </div>
              </section>
              <section
                class="settings-group"
                :aria-label="t('ui.authentication')"
              >
                <h3>{{ t("ui.authentication") }}</h3>
                <div class="setting-row">
                  <div class="setting-label">
                    <label for="liveness">{{ t("liveness.title") }}</label
                    ><UiHelp
                      :text="t('ui.livenessHelp') + ' ' + t('liveness.notice')"
                      :label="t('ui.help')"
                    /><span
                      v-if="settings.liveness === 'none'"
                      class="state-tag"
                      >{{ t("ui.livenessOff") }}</span
                    >
                  </div>
                  <UiSelect
                    id="liveness"
                    v-model="settings.liveness"
                    :options="livenessOptions"
                    :label="t('liveness.title')"
                    :disabled="busy || !info.admin"
                  />
                </div>
                <div class="setting-row">
                  <div class="setting-label">
                    <label id="coldboot-label">{{
                      t("ui.autoRecognize")
                    }}</label
                    ><UiHelp
                      :text="t('ui.coldBootHelp')"
                      :label="t('ui.help')"
                    />
                  </div>
                  <UiSwitch
                    v-model="settings.coldBootAuto"
                    :label="t('ui.autoRecognize')"
                    :disabled="busy || !info.admin"
                  />
                </div>
              </section>
              <section class="settings-group" :aria-label="t('ui.appearance')">
                <h3>{{ t("ui.appearance") }}</h3>
                <div class="setting-row">
                  <div class="setting-label">
                    <label for="language">{{ t("settings.language") }}</label
                    ><UiHelp
                      :text="t('ui.languageHelp')"
                      :label="t('ui.help')"
                    />
                  </div>
                  <UiSelect
                    id="language"
                    v-model="language"
                    :options="languageOptions"
                    :label="t('settings.language')"
                  />
                </div>
              </section>
            </div>
            <div v-if="info.admin" class="save-bar">
              <span :class="{ unsaved: dirty }">{{
                t(dirty ? "ui.unsaved" : "ui.settingsSaved")
              }}</span>
              <div class="save-actions">
                <UiButton
                  :disabled="busy || !dirty"
                  @click="settings = JSON.parse(savedSettings)"
                  >{{ t("ui.resetChanges") }}</UiButton
                ><UiButton
                  variant="primary"
                  :disabled="busy || !dirty"
                  @click="run(saveSettings)"
                  >{{ t("action.save") }}</UiButton
                >
              </div>
            </div>
          </template>
          <template v-else>
            <div class="section-heading">
              <h2 id="diagnostics-title">{{ t("ui.diagnosticsTitle") }}</h2>
              <UiButton
                icon="refresh"
                :disabled="busy"
                @click="run(loadDiagnostics)"
                >{{ t("ui.runCheck") }}</UiButton
              >
            </div>
            <div class="scroll-content">
              <div class="health-grid">
                <div>
                  <span>{{ t("ui.broker") }}</span
                  ><strong :class="health ? 'state-good' : 'state-warning'">{{
                    t(health ? "ui.connected" : "ui.offline")
                  }}</strong>
                </div>
                <div>
                  <span>{{ t("model.title") }}</span
                  ><strong
                    :class="health?.modelReady ? 'state-good' : 'state-warning'"
                    >{{
                      t(health?.modelReady ? "ui.verified" : "ui.needsSetup")
                    }}</strong
                  >
                </div>
                <div>
                  <span>{{ t("ui.faceProfiles") }}</span
                  ><strong>{{ compatibleCount }} / {{ faces.length }}</strong>
                </div>
              </div>
              <div v-if="diagnostic" class="check-result">
                <UiIcon
                  :name="diagnostic.workerInferenceReady ? 'check' : 'warning'"
                /><span>{{
                  t(
                    diagnostic.workerInferenceReady
                      ? "ui.inferenceChecked"
                      : "ui.checkIncomplete",
                  )
                }}</span
                ><span v-if="diagnostic.cameraError" class="state-warning">{{
                  t(diagnostic.cameraError)
                }}</span>
              </div>
              <div class="log-heading">
                <h3>{{ t("ui.events") }}</h3>
                <UiSelect
                  v-model="logFilter"
                  :label="t('ui.logFilter')"
                  :options="[
                    { value: 'all', label: t('ui.allEvents') },
                    { value: 'errors', label: t('ui.errorsOnly') },
                  ]"
                />
              </div>
              <div
                class="log-viewer"
                :class="{ 'is-empty': !filteredLogs.length }"
                role="log"
                :aria-label="t('ui.events')"
              >
                <p v-if="!filteredLogs.length" class="log-empty">
                  {{ t(diagnostic ? "ui.noEvents" : "ui.checkPrompt") }}
                </p>
                <div
                  v-for="(entry, index) in filteredLogs"
                  :key="index"
                  class="log-entry"
                  :class="{ failure: isErrorEvent(entry) }"
                >
                  <time>{{ entry.timestamp || "—" }}</time>
                  <div>
                    <strong>{{ eventTitle(entry.event) }}</strong>
                    <p v-if="entry.code">{{ t(entry.code) }}</p>
                    <small v-if="typeof entry.status === 'number'"
                      >NTSTATUS 0x{{
                        (entry.status >>> 0).toString(16).padStart(8, "0")
                      }}
                      / 0x{{
                        ((entry.substatus || 0) >>> 0)
                          .toString(16)
                          .padStart(8, "0")
                      }}</small
                    >
                  </div>
                </div>
              </div>
              <div class="actions">
                <UiButton
                  icon="download"
                  :disabled="!diagnostic || busy"
                  @click="exportDiagnostics"
                  >{{ t("action.export") }}</UiButton
                >
              </div>
              <details v-if="diagnostic" class="technical">
                <summary>{{ t("ui.technicalDetails") }}</summary>
                <pre>{{ JSON.stringify(diagnostic, null, 2) }}</pre>
              </details>
              <div class="deployment-panel">
                <div>
                  <h3>{{ t("deployment.title") }}</h3>
                  <p>
                    {{
                      t(
                        deploymentState?.trustedInstall === false
                          ? "deployment.installRequired"
                          : "deployment.description",
                      )
                    }}
                  </p>
                  <span class="deployment-status" role="status">{{
                    t(deploymentStatusText)
                  }}</span>
                </div>
                <UiButton
                  variant="primary"
                  icon="power"
                  :disabled="
                    busy ||
                    recoveryPending ||
                    deploymentPending ||
                    deploymentState?.trustedInstall === false
                  "
                  @click="openModal('deploy')"
                  >{{
                    t(
                      deploymentState?.enabled &&
                        deploymentState?.service === "running"
                        ? "deployment.repair"
                        : "deployment.action",
                    )
                  }}</UiButton
                >
              </div>
              <div class="recovery-panel">
                <div>
                  <h3>{{ t("recovery.title") }}</h3>
                  <p>{{ t("recovery.description") }}</p>
                </div>
                <UiButton
                  icon="shield"
                  :disabled="
                    busy || recoveryDone || recoveryPending || deploymentPending
                  "
                  @click="openModal('recover')"
                  >{{
                    t(recoveryDone ? "recovery.completed" : "recovery.action")
                  }}</UiButton
                >
              </div>
            </div>
          </template>
        </section>
      </Transition>
    </main>
    <UiDialog
      :open="dialogOpen"
      :busy="modalBusy"
      :title="modalTitle"
      :close-label="t('ui.close')"
      @request-close="dismiss"
      @opened="focusModal"
      @closed="finishDismiss"
    >
      <template v-if="modal">
        <template v-if="modal.kind === 'rename'"
          ><div class="dialog-name-field">
            <input
              ref="nameInput"
              v-model="editName"
              maxlength="80"
              :aria-label="t('face.label')"
              :placeholder="t('face.label')"
              :disabled="modalBusy"
              :aria-invalid="!!modalError"
              :aria-describedby="modalError ? 'modal-error' : undefined"
              @keydown.enter.prevent="confirmModal"
            /></div
        ></template>
        <template v-else-if="modal.kind === 'about'"
          ><div class="about-brand">
            <UiIcon name="brand" :size="48" /><span
              >FaceLogin Console<small>{{ info.version }}</small></span
            >
          </div>
          <p>{{ t("ui.aboutDescription") }}</p>
          <p>{{ t("privacy.noPhotos") }}</p></template
        >
        <p v-else-if="modal.kind === 'message'" class="message-details">
          {{ modal.message }}
        </p>
        <p v-else-if="modal.kind === 'delete'">
          {{ t("ui.deleteHelp") }} <strong>“{{ modal.face.label }}”</strong>
        </p>
        <p v-else-if="modal.kind === 'deploy'">{{ t("deployment.confirm") }}</p>
        <p v-else-if="modal.kind === 'recover'">{{ t("recovery.confirm") }}</p>
        <p v-else-if="modal.kind === 'model'">
          {{ t("model.switchWarning") }} <strong>{{ model }}</strong>
        </p>
        <p v-else>{{ t("ui.discardHelp") }}</p>
        <Transition name="notice"
          ><p
            v-if="modalError"
            id="modal-error"
            class="modal-error"
            role="alert"
          >
            {{ modalError }}
          </p></Transition
        >
      </template>
      <template #actions
        ><template v-if="modal"
          ><UiButton
            v-if="modal.kind === 'about' || modal.kind === 'message'"
            variant="primary"
            autofocus
            @click="dismiss"
            >{{ t("ui.close") }}</UiButton
          ><template v-else
            ><UiButton autofocus :disabled="modalBusy" @click="dismiss">{{
              t("action.cancel")
            }}</UiButton
            ><UiButton
              :variant="
                ['delete', 'recover'].includes(modal.kind)
                  ? 'danger'
                  : 'primary'
              "
              :loading="modalBusy"
              :disabled="
                (['recover', 'deploy'].includes(modal.kind) &&
                  (recoveryPending || deploymentPending)) ||
                (modal.kind === 'rename' &&
                  (!validFaceName(editName) ||
                    editName.trim() === modal.face.label))
              "
              @click="confirmModal"
              >{{
                t(
                  modal.kind === "rename"
                    ? "ui.saveName"
                    : modal.kind === "delete"
                      ? "action.delete"
                      : modal.kind === "deploy"
                        ? "deployment.action"
                        : modal.kind === "recover"
                          ? "recovery.action"
                          : "ui.confirm",
                )
              }}</UiButton
            ></template
          ></template
        ></template
      >
    </UiDialog>
  </div>
</template>
