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
  previewPrimaryAction,
  legacyJpegUrl,
  previewPollDelay,
} from "./preview-renderer";
import { PreviewOverlay } from "./preview-overlay";
import { PreviewLatency } from "./preview-latency";
import { trackingOverlay } from "./tracking-overlay";
import UiIcon from "./components/UiIcon.vue";
import UiButton from "./components/UiButton.vue";
import UiSelect from "./components/UiSelect.vue";
import UiSegmented from "./components/UiSegmented.vue";
import UiSlider from "./components/UiSlider.vue";
import UiSwitch from "./components/UiSwitch.vue";
import UiHelp from "./components/UiHelp.vue";
import UiDialog from "./components/UiDialog.vue";
import AboutCard from "./components/AboutCard.vue";
import {
  call,
  diagnosticsSnapshot,
  onConsoleVisibility,
  onSessionInvalidated,
  windowCommand,
} from "./bridge";
import {
  diagnosticRefresh,
  groupEvents,
  type DiagnosticEvent,
} from "./diagnostics";
import { translate } from "./i18n";
import { useAutoDismiss } from "./auto-dismiss";
import {
  canEnableFromEnrollment,
  deploymentStatusKey,
  type DeploymentStatus,
} from "./deployment-state";
import {
  livenessChoices,
  livenessThresholdForSave,
  livenessThresholdRange,
  mergeSettingsDraft,
  validFaceName,
} from "./ui-state";
type Page = "enroll" | "faces" | "settings" | "diagnostics";
const launchMode = new URLSearchParams(location.search).get("mode");
const settingsOnly = launchMode === "admin";
const setupLaunch = launchMode === "setup";
const deploymentPrompt = ref<"saved" | "existing" | null>(null);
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
const customTitleBar = ref(false);
const serviceStatus = computed(() =>
  t(busy.value ? "status.working" : health.value ? "ui.connected" : "ui.offline"),
);
const settings = ref<any>({
  model: "buffalo_l",
  camera: "",
  rotation: 0,
  liveness: "antispoof",
  antispoofThreshold: 2.0,
  livenessThreshold: 0.8,
  coldBootAuto: true,
  resident: false,
  language: "auto",
});
const savedSettings = ref(""),
  dirty = computed(
    () =>
      savedSettings.value !== "" &&
      JSON.stringify(settings.value) !== savedSettings.value,
  );
type DiagnosticSnapshot = {
  model?: string;
  modelReady?: boolean;
  residentStatus?: string;
  faceCounts?: { compatible: number; total: number };
  identity?: { kind?: string; verified?: boolean };
  events?: DiagnosticEvent[];
};
const diagnostic = ref<DiagnosticSnapshot | null>(null);
const logFilter = ref("all");
const diagnosticsLoading = ref(false);
const diagnosticsFailed = ref(false);
const diagnosticsConnected = ref<boolean | null>(null);
const diagnosticsUpdated = ref(0);
const diagnosticsNow = ref(new Date());
const logGroups = computed(() =>
  groupEvents(
    diagnostic.value?.events ?? [],
    resolvedLanguage.value,
    t,
    logFilter.value === "errors",
    diagnosticsNow.value,
  ),
);
const session = ref(""),
  frame = ref<any>({ state: "idle" }),
  image = ref(""),
  label = ref(""),
  previewError = ref("");
let timer: ReturnType<typeof setTimeout> | undefined,
  generation = 0,
  lastSequence = -1;
const cameraAction = computed(() =>
  previewPrimaryAction(frame.value.state, !!image.value, !!previewError.value),
);
const openingCamera = computed(() => cameraAction.value === "opening");
const cameraActionLabel = {
  open: "ui.openCamera",
  opening: "ui.openingCamera",
  capture: "ui.startCapture",
  capturing: "ui.stateCapturing",
  retry: "ui.retry",
} as const;
const cameraActionIcon = {
  open: "camera",
  opening: "spinner",
  capture: "scan",
  capturing: "spinner",
  retry: "refresh",
} as const;
const cameraActionText = computed(() => t(cameraActionLabel[cameraAction.value]));
const cameraButton = ref<InstanceType<typeof UiButton>>();
const canStopPreview = computed(
  () =>
    !!session.value &&
    ["preparing", "preview", "capturing"].includes(frame.value.state),
);
const cameraStartBlocked = computed(
  () =>
    (cameraAction.value === "open" || cameraAction.value === "retry") &&
    (!health.value?.modelReady || faces.value.length >= 10),
);
const currentUser = computed(
  () => health.value?.identity?.username || t("account.current"),
);
const compatibleCount = computed(
  () => faces.value.filter((f) => f.compatible).length,
);
const canOfferEnrollmentDeployment = computed(
  () =>
    !settingsOnly &&
    !recoveryPending.value &&
    !deploymentPending.value &&
    canEnableFromEnrollment(
      deploymentState.value,
      health.value?.modelReady === true,
      compatibleCount.value,
    ),
);
type ModelStatus = { state: "ready" | "missing" | "repair"; compatible?: number; liveness?: string[] };
const modelCatalog = ref<Record<string, ModelStatus>>({});
const activeModel = computed(() => health.value?.model ?? JSON.parse(savedSettings.value || "{}").model);
function modelName(id: string) {
  return t(id === "antelopev2" ? "ui.modelAccurate" : "ui.modelStandard");
}
const modelOptions = computed(() =>
  ["buffalo_l", "antelopev2"].map((value) => {
    const state = modelCatalog.value[value]?.state;
    const hint = state === "missing" ? "model.hintMissing"
      : state === "repair" ? "model.hintRepair"
      : value === activeModel.value ? "model.hintActive"
      : state === "ready" ? "model.hintReady" : "model.hintUnknown";
    return { value, label: modelName(value), hint: t(hint), actionOnly: state !== "ready" };
  }),
);
async function refreshModelCatalog(imported = false) {
  modelCatalog.value = await call("modelCatalog", { imported });
}
watch(page, (value) => {
  if (value === "settings") void refreshModelCatalog().catch(() => {});
}, { immediate: true });
async function selectModel(value: string | number) {
  if (busy.value || !info.value.admin || typeof value !== "string") return;
  const checked = modelCatalog.value[value];
  if (!checked) {
    await run(() => refreshModelCatalog());
    if (modelCatalog.value[value]) await selectModel(value);
    return;
  }
  if (checked.state === "ready") {
    settings.value.model = value;
  } else {
    await openModal("importModel", { model: value, repair: checked.state === "repair" });
  }
}
const logFilterOptions = computed(() => [
  { value: "all", label: t("ui.allEvents") },
  { value: "errors", label: t("ui.errorsOnly") },
]);
const captureStateText = computed(() => {
  if (openingCamera.value) return t("ui.openingCamera");
  if (cameraAction.value === "retry") return t("ui.stateFailed");
  const key: Record<string, string> = {
    idle: "ui.stateIdle",
    preview: "ui.statePreview",
    capturing: "ui.stateCapturing",
    ready: "ui.stateReady",
  };
  return t(key[frame.value.state] || "ui.stateIdle");
});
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
  if (key === "credential.cancelled") {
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
  const result = await call<any>("faces");
  faces.value = result.faces;
  // Schema-1 settings rows may predate liveness/cold-boot fields. Normalize
  // them before the admin can save the otherwise valid existing settings.
  const received = {
    model: "buffalo_l",
    camera: "",
    rotation: 0,
    liveness: "antispoof",
    antispoofThreshold: 2.0,
    livenessThreshold: 0.8,
    coldBootAuto: true,
    resident: false,
    language: "auto",
    ...(result.settings || {}),
  };
  settings.value = draft
    ? mergeSettingsDraft(saved, draft, received)
    : received;
  savedSettings.value = JSON.stringify(received);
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
const renderedFrame = ref<any>({});
const previewOverlay = new PreviewOverlay();
const previewLatency = new PreviewLatency();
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
  reportPreviewDecodeError,
);
function reportPreviewDecodeError() {
  if (previewError.value) return;
  image.value = "";
  renderedFrame.value = {};
  resetOverlay();
  previewError.value = t("camera.previewDecodeFailed");
  showError(new Error("camera.previewDecodeFailed"));
}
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
    reportPreviewDecodeError();
    return;
  }
  previewRenderer.push(source, { ...metadata, receivedAt: performance.now() });
}
function clearPreview(state: "idle" | "preparing" = "idle") {
  ++generation;
  clearTimeout(timer);
  const token = session.value;
  const latency = token ? previewLatency.summary() : undefined;
  session.value = "";
  frame.value = { state };
  setImage();
  label.value = "";
  return { token, previewLatency: latency };
}
async function stopPreview(state: "idle" | "preparing" = "idle") {
  const body = clearPreview(state);
  if (!body.token) return;
  try {
    await call("previewCancel", body);
  } catch (reason) {
    if (!(reason instanceof Error) || reason.message !== "enrollment.expired")
      throw reason;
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
      if (previewUrl && result.frameId !== lastRenderedId)
        setImage(previewUrl, {
          ...result,
          overlayAgeMs: (result.overlayAgeMs ?? 10000) + received - dispatched,
        });
    }
    if (result.state === "failed" || result.state === "cancelled") {
      session.value = "";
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
  if (busy.value || openingCamera.value || cameraStartBlocked.value) return;
  error.value = notice.value = "";
  // Enter the opening state before any bridge request, including retake cleanup.
  const cleanup = stopPreview("preparing");
  const epoch = generation;
  try {
    await cleanup;
    if (epoch !== generation) return;
    const result = await call<{ token: string }>("previewStart", {
      previewFormat: "jpeg-base64-v1",
    });
    if (epoch !== generation) {
      void call("previewCancel", { token: result.token }).catch(() => {});
      return;
    }
    session.value = result.token;
    lastSequence = -1;
    void poll(epoch);
  } catch (reason) {
    if (epoch !== generation) return;
    frame.value = { state: "failed" };
    showError(reason);
  }
}
async function capture() {
  const epoch = generation;
  try {
    await call("previewCapture", { token: session.value });
    if (epoch === generation) frame.value.state = "capturing";
  } catch (reason) {
    if (epoch === generation) throw reason;
  }
}
function activateCameraAction() {
  if (busy.value || cameraStartBlocked.value) return;
  if (cameraAction.value === "capture") return run(capture);
  if (cameraAction.value === "open" || cameraAction.value === "retry")
    return startPreview();
}
async function closeCamera(event: MouseEvent) {
  await run(() => stopPreview());
  await nextTick();
  if (event.detail === 0 && document.activeElement === document.body)
    cameraButton.value?.$el.focus();
}
async function commit() {
  await call("commit", {
    nonce: frame.value.nonce,
    label: label.value.trim() || t("face.default"),
  });
  notice.value = t("setup.profileSaved");
  try {
    await stopPreview();
  } catch {
    // The Broker already committed the profile. Preview cleanup can be retried independently.
  }
  await refresh();
  try {
    await readDeploymentStatus();
  } catch {
    return;
  }
  if (
    deploymentState.value?.enabled &&
    deploymentState.value.service === "running"
  ) {
    notice.value = t("ui.savedTest");
  } else if (canOfferEnrollmentDeployment.value) {
    deploymentPrompt.value = "saved";
  }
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
watch([deploymentPrompt, busy, modal, page], () => {
  const reason = deploymentPrompt.value;
  if (!reason || busy.value || modal.value || page.value !== "enroll") return;
  deploymentPrompt.value = null;
  if (canOfferEnrollmentDeployment.value)
    void openModal("deploy", { setup: reason });
});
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
  livenessChoices(modelCatalog.value[settings.value.model]?.liveness ?? health.value?.availableLiveness, t),
);
const livenessUnavailable = computed(
  () =>
    settings.value.liveness !== "none" &&
    !!(modelCatalog.value[settings.value.model]?.liveness ?? health.value?.availableLiveness) &&
    !(modelCatalog.value[settings.value.model]?.liveness ?? health.value?.availableLiveness).includes(settings.value.liveness),
);
const languageOptions = computed(() => [
  { value: "auto", label: t("ui.followSystem") },
  { value: "zh-CN", label: "简体中文" },
  { value: "en-US", label: "English" },
  { value: "ko-KR", label: "한국어" },
]);
const modalTitle = computed(() => {
  const item = modal.value;
  if (item?.setup)
    return t(item.setup === "saved" ? "setup.savedTitle" : "setup.enableTitle");
  if (item?.kind === "importModel" || item?.kind === "switchModel") return modelName(item.model);
  return t(item?.kind === "about" ? "ui.about" : "ui.modal." + item?.kind);
});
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
    if (item.kind === "deploy") {
      await call("deploy", {
        confirmed: true,
        ...(item.setup ? { afterEnrollment: true } : {}),
      });
      completed = true;
      recoveryDone.value = false;
      notice.value = t("deployment.success");
      await readDeploymentStatus();
      await refresh(true);
      return;
    }
    if (item.kind === "importModel") {
      await call("importModel", { model: item.model });
      completed = true;
      await refreshModelCatalog(true);
      notice.value = t("model.importReady");
      return;
    }
    if (item.kind === "switchModel") {
      await saveSettings();
      completed = true;
      return;
    }
    if (item.kind === "recover") {
      await call("recover", { confirmed: true });
      recoveryDone.value = true;
      health.value = diagnostic.value = null;
      diagnosticsConnected.value = false;
      diagnosticsUpdated.value = 0;
      diagnosticsFailed.value = false;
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
      await refresh();
      notice.value = t("status.saved");
    }
  } catch (reason) {
    const failure = reason instanceof Error ? reason.message : String(reason);
    if (item.kind === "importModel" && failure === "model.importCancelled") {
      completed = true;
      return;
    }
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
async function saveSettings() {
  const previous = JSON.parse(savedSettings.value || "{}").livenessThreshold;
  const update = {
    ...settings.value,
    livenessThreshold: livenessThresholdForSave(settings.value.livenessThreshold, previous),
  };
  try {
    await call("settings", update);
  } catch (reason) {
    void refreshModelCatalog().catch(() => {});
    throw reason;
  }
  settings.value = update;
  savedSettings.value = JSON.stringify(update);
  notice.value = t("status.saved");
  try {
    await refresh();
    if (page.value === "settings") void refreshModelCatalog().catch(() => {});
  } catch (reason) {
    showError(reason);
  }
}
async function requestSaveSettings() {
  const id = settings.value.model;
  if (id !== activeModel.value && modelCatalog.value[id]?.compatible === 0) {
    await openModal("switchModel", { model: id });
    return;
  }
  await run(saveSettings);
}
const nativeVisible = ref(true);
const pageVisible = ref(!document.hidden);
const removeVisibilityListener = onConsoleVisibility((visible) => {
  nativeVisible.value = visible;
});
function updateDocumentVisibility() {
  pageVisible.value = !document.hidden;
}
const diagnosticPoll = diagnosticRefresh(
  () =>
    diagnosticsSnapshot<{
      diagnostic?: DiagnosticSnapshot;
      deployment?: DeploymentStatus;
    }>(),
  (response) => {
    diagnosticsNow.value = new Date();
    if (
      response.deployment &&
      !recoveryPending.value &&
      !deploymentPending.value
    ) {
      deploymentState.value = response.deployment;
      if (response.deployment.enabled) recoveryDone.value = false;
    }
    if (!response.diagnostic) {
      const offline =
        response.deployment?.service === "stopped" ||
        response.deployment?.service === "missing";
      diagnosticsConnected.value = offline ? false : null;
      diagnosticsFailed.value = true;
      return;
    }
    diagnosticsConnected.value = true;
    diagnosticsFailed.value = false;
    diagnostic.value = response.diagnostic;
    diagnosticsUpdated.value = diagnosticsNow.value.getTime();
  },
  () => {
    diagnosticsConnected.value = null;
    diagnosticsFailed.value = true;
  },
  (value) => {
    diagnosticsLoading.value = value;
  },
);
watch(
  () =>
    page.value === "diagnostics" &&
    pageVisible.value &&
    nativeVisible.value &&
    !busy.value &&
    !recoveryPending.value &&
    !deploymentPending.value,
  diagnosticPoll.setActive,
  { immediate: true, flush: "sync" },
);
onMounted(() =>
  document.addEventListener("visibilitychange", updateDocumentVisibility),
);
const diagnosticOverview = computed(() => {
  const current = diagnostic.value;
  const connected = diagnosticsConnected.value;
  const count = current?.faceCounts;
  const resident = current?.residentStatus;
  const residentNames: Record<string, string> = {
    off: "diag.residentOnDemand",
    warming: "diag.residentWarming",
    ready: "diag.residentReady",
    active: "diag.residentActive",
    degraded: "diag.residentDegraded",
  };
  return {
    statuses: [
      {
        label: "diag.service",
        value: t(
          connected === true
            ? "diag.connected"
            : connected === false
              ? "diag.disconnected"
              : "diag.unknown",
        ),
        tone:
          connected === true
            ? "good"
            : connected === false
              ? "warning"
              : "neutral",
      },
      {
        label: "diag.resident",
        value: t(residentNames[resident ?? ""] ?? "diag.unknown"),
        tone:
          resident === "ready" || resident === "active"
            ? "good"
            : resident === "degraded"
              ? "warning"
              : "neutral",
      },
    ],
    model:
      current?.model === "antelopev2"
        ? t("ui.modelAccurate")
        : current?.model === "buffalo_l"
          ? t("ui.modelStandard")
          : t("diag.unknown"),
    modelDetail: current
      ? t(current.modelReady ? "ui.verified" : "ui.needsSetup")
      : undefined,
    modelWarning: current?.modelReady === false,
    faces: count
      ? t("diag.compatibleCount")
          .replace("{compatible}", String(count.compatible))
          .replace("{total}", String(count.total))
      : "—",
  };
});
const updatedTime = computed(() =>
  diagnosticsUpdated.value
    ? new Date(diagnosticsUpdated.value).toLocaleTimeString(
        resolvedLanguage.value,
        { hourCycle: "h23" },
      )
    : "",
);
function exportDiagnostics() {
  if (!diagnostic.value) return;
  const data = {
    ...diagnostic.value,
    identity: {
      kind: diagnostic.value.identity?.kind,
      verified: diagnostic.value.identity?.verified,
    },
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
    customTitleBar.value = !!info.value.customTitleBar;
    await nextTick();
    void call<{ enabled: boolean }>("windowChromeReady")
      .then(({ enabled }) => { customTitleBar.value = enabled; })
      .catch(() => { customTitleBar.value = false; });
    try {
      await readDeploymentStatus();
    } catch {}
    await refresh();
    if (setupLaunch && canOfferEnrollmentDeployment.value)
      deploymentPrompt.value = "existing";
    await refreshCameras();
  }),
);
const removeSessionListener = onSessionInvalidated(() => {
  deploymentPrompt.value = null;
  if (modal.value?.setup && !modalBusy.value) dismiss();
  clearPreview();
  notice.value = t("enrollment.sessionChanged");
});
onBeforeUnmount(() => {
  notification.dispose();
  removeSessionListener();
  removeVisibilityListener();
  document.removeEventListener("visibilitychange", updateDocumentVisibility);
  diagnosticPoll.setActive(false);
  void stopPreview().catch(() => {});
});
</script>
<template>
  <div class="instrument" :class="{ 'custom-titlebar': customTitleBar, 'dialog-active': !!modal }">
    <header class="topbar">
      <div class="brand">
        <UiIcon name="brand" :size="24" class="brand-symbol" />
        <h1>FaceLogin <span>Console</span></h1>
      </div>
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
          {{ t("ui.nav." + item) }}
        </button>
      </nav>
      <div class="top-status">
        <span class="service-indicator" role="status">
          <span class="service-mark" aria-hidden="true">
            <UiIcon v-if="busy" name="spinner" :size="14" />
            <i v-else :class="{ on: health }" />
          </span>
          <span class="service-label">{{ serviceStatus }}</span>
        </span>
        <UiButton
          variant="ghost"
          class="version"
          :disabled="busy"
          :aria-label="t('ui.about')"
          :title="t('ui.about')"
          @click="openModal('about')"
          ><span class="version-number">{{ info.version }}</span
          ><UiIcon name="info" :size="14"
        /></UiButton>
      </div>
      <div v-if="customTitleBar" class="window-controls" role="group" :aria-label="t('ui.windowControls')">
        <UiButton
          variant="ghost"
          class="window-control"
          :aria-label="t('ui.windowMinimize')"
          :title="t('ui.windowMinimize')"
          @click="windowCommand('windowMinimize')"
        ><UiIcon name="minimize" :size="16" /></UiButton>
        <UiButton
          variant="ghost"
          class="window-control window-close"
          :aria-label="t('ui.windowClose')"
          :title="t('ui.windowClose')"
          @click="windowCommand('windowClose')"
        ><UiIcon name="close" :size="16" /></UiButton>
      </div>
    </header>
    <Transition name="notice"
      ><div
        v-if="error || notice"
        class="notification"
        :class="{ error: !!error }"
        :role="error ? 'alert' : 'status'"
        @mouseenter="notification.setHovered(true)"
        @mouseleave="notification.setHovered(false)"
      >
        <UiIcon :name="error ? 'warning' : 'check'" /><span
          :title="error || notice"
          >{{ error || notice }}</span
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
            <div class="page-toolbar">
              <div class="page-heading">
                <h2 id="enroll-title">{{ t("ui.enrollTitle") }}</h2>
              </div>
            </div>
            <div class="enroll-stage">
              <div class="viewfinder" :class="{ live: !!image }">
                <img
                  v-if="image"
                  :src="image"
                  :alt="t('enrollment.preview')"
                  draggable="false"
                />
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
                <Transition name="preview">
                  <div
                    v-if="!image"
                    class="viewfinder-placeholder"
                    :class="{ opening: openingCamera }"
                  >
                    <UiIcon name="brand" :size="72" class="preview-brand" />
                    <p :aria-hidden="openingCamera || undefined">
                      {{
                        t(previewPlaceholderKey(frame.state, !!previewError))
                      }}
                    </p>
                  </div>
                </Transition>
                <div
                  class="viewfinder-status"
                  :class="{ 'announcement-only': openingCamera }"
                  role="status"
                >
                  <i
                    aria-hidden="true"
                    class="status-pip"
                    :class="{
                      on:
                        !previewError &&
                        (frame.state === 'ready' ||
                          frame.status === 'vision.ready'),
                    }"
                  /><span>{{ captureStateText }}</span>
                </div>
                <span
                  v-if="image && frame.width && frame.state !== 'ready'"
                  class="viewfinder-resolution"
                  >{{ frame.width }} × {{ frame.height }}</span
                >
                <div class="enroll-actions viewfinder-actions">
                <div v-if="frame.state === 'ready'" class="save-dock">
                  <div class="save-name">
                    <label for="face-label">{{ t("face.label") }}</label>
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
                  <div class="save-actions">
                    <UiButton
                      :disabled="busy"
                      icon="refresh"
                      @click="startPreview"
                      >{{ t("ui.retake") }}</UiButton
                    ><UiButton
                      variant="primary"
                      :disabled="busy"
                      @click="run(commit)"
                      >{{ t("action.verifySave") }}</UiButton
                    >
                  </div>
                </div>
                <template v-else>
                  <div class="action-row">
                    <div class="camera-control">
                      <UiButton
                        ref="cameraButton"
                        class="camera-action"
                        variant="primary"
                        :disabled="busy || cameraStartBlocked"
                        :aria-disabled="
                          openingCamera || cameraAction === 'capturing' || undefined
                        "
                        :aria-busy="openingCamera || undefined"
                        :aria-label="cameraActionText"
                        :title="
                          cameraStartBlocked && faces.length >= 10
                            ? t('ui.profileLimit')
                            : undefined
                        "
                        @click="activateCameraAction"
                      >
                        <span class="camera-action-content" aria-hidden="true">
                          <Transition name="camera-action">
                            <span :key="cameraAction" class="camera-action-label">
                              <UiIcon :name="cameraActionIcon[cameraAction]" />
                              {{ cameraActionText }}
                            </span>
                          </Transition>
                        </span>
                      </UiButton>
                      <div v-if="canStopPreview" class="camera-close-reveal">
                        <UiButton
                          class="camera-close"
                          :disabled="busy"
                          :aria-label="t('ui.stopCamera')"
                          :title="t('ui.stopCamera')"
                          icon="close"
                          @click="closeCamera"
                        />
                      </div>
                    </div>
                    <UiButton
                      v-if="!session && !openingCamera && canOfferEnrollmentDeployment"
                      class="camera-secondary"
                      icon="shield"
                      :disabled="busy"
                      @click="openModal('deploy', { setup: 'existing' })"
                      >{{ t("setup.enableTitle") }}</UiButton
                    >
                  </div>
                  <UiButton
                    v-if="health?.modelReady === false"
                    variant="ghost"
                    :disabled="busy"
                    @click="navigate('settings')"
                    >{{ t("ui.configureModel") }}</UiButton
                  >
                </template>
                </div>
              </div>
            </div>
          </template>
          <template v-else-if="page === 'faces'">
            <div class="page-toolbar">
              <div class="page-heading">
                <h2 id="faces-title">{{ t("ui.facesTitle") }}</h2>
                <span class="count-badge">{{ faces.length }} / 10</span>
              </div>
            </div>
            <div class="faces-summary">
              <span
                ><small>{{ t("ui.account") }}</small
                ><strong>{{ currentUser }}</strong></span
              >
              <span
                ><small>{{ t("ui.available") }}</small
                ><strong>{{ compatibleCount }} / {{ faces.length }}</strong></span
              >
              <UiButton
                class="faces-add"
                variant="primary"
                icon="plus"
                :disabled="busy || faces.length >= 10"
                @click="navigate('enroll')"
                >{{ t("action.enroll") }}</UiButton
              >
            </div>
            <div class="scroll-content faces-content">
              <div v-if="!faces.length" class="empty-state compact">
                <UiIcon name="brand" :size="32" />
                <span>{{ t("ui.noProfiles") }}</span>
                <UiButton
                  variant="primary"
                  icon="plus"
                  @click="navigate('enroll')"
                  >{{ t("ui.enrollFirst") }}</UiButton
                >
              </div>
              <div v-else class="face-table">
                <div class="face-table-head" aria-hidden="true">
                  <span></span><span>{{ t("ui.name") }}</span
                  ><span>{{ t("ui.createdAt") }}</span
                  ><span>{{ t("ui.actions") }}</span>
                </div>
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
                    <span
                      :class="face.compatible ? 'state-good' : 'state-warning'"
                      >{{
                        t(
                          face.damaged ? "face.damaged" : face.compatible ? "face.compatible" : "face.reenroll",
                        )
                      }}</span
                    >
                  </div>
                  <time class="face-date">{{ displayDate(face.createdAt) }}</time>
                  <div class="face-actions">
                    <UiButton
                      variant="ghost"
                      icon="edit"
                      :aria-label="t('ui.rename')"
                      :title="t('ui.rename')"
                      :disabled="busy"
                      @click="openModal('rename', { face })"
                    /><UiButton
                      variant="ghost"
                      class="danger-text"
                      icon="trash"
                      :aria-label="t('action.delete')"
                      :title="t('action.delete')"
                      :disabled="busy"
                      @click="openModal('delete', { face })"
                    />
                  </div>
                </article>
              </div>
              <section class="credential-section">
                <div class="credential-heading">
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
              </section>
            </div>
          </template>
          <template v-else-if="page === 'settings'">
            <div class="page-toolbar">
              <div class="page-heading">
                <h2 id="settings-title">{{ t("ui.settingsTitle") }}</h2>
                <span class="badge">{{
                  t(info.admin ? "ui.admin" : "ui.personal")
                }}</span>
              </div>
            </div>
            <div v-if="!info.admin" class="permission-note compact">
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
            <div class="scroll-content settings-content">
              <div class="settings-layout">
                <section class="settings-panel">
                  <div class="panel-head">
                    <h3>{{ t("settings.camera") }}</h3>
                  </div>
                  <div class="setting-row">
                    <div class="setting-label">
                      <label for="camera">{{ t("ui.cameraDevice") }}</label
                      ><UiHelp
                        :text="t('ui.cameraHelp')"
                        :label="t('ui.help')"
                      />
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
                <section class="settings-panel">
                  <div class="panel-head">
                    <h3>{{ t("model.title") }}</h3>
                    <UiHelp
                      :text="t('model.switchWarning')"
                      :label="t('ui.help')"
                    />
                  </div>
                  <div class="setting-row model-setting">
                    <div class="setting-label">
                      <label>{{ t("ui.model") }}</label>
                    </div>
                    <div class="model-control">
                      <UiSegmented
                        :model-value="settings.model"
                        @update:model-value="selectModel"
                        class="model-segment"
                        :options="modelOptions"
                        :label="t('model.title')"
                        :disabled="busy || !info.admin"
                      />
                    </div>
                  </div>
                </section>
                <section class="settings-panel">
                  <div class="panel-head">
                    <h3>{{ t("ui.authentication") }}</h3>
                    <UiHelp
                      :text="t('ui.livenessHelp') + ' ' + t('liveness.notice')"
                      :label="t('ui.help')"
                    />
                  </div>
                  <div class="setting-row">
                    <div class="setting-label">
                      <label>{{ t("liveness.title") }}</label>
                      <span
                        v-if="livenessUnavailable"
                        class="state-tag warning"
                        >{{ t("liveness.unavailable") }}</span
                      >
                    </div>
                    <UiSegmented
                      v-model="settings.liveness"
                      :options="livenessOptions"
                      :label="t('liveness.title')"
                      :disabled="busy || !info.admin"
                    />
                  </div>
                  <div v-if="settings.liveness !== 'none'" class="setting-row">
                    <div class="setting-label">
                      <label for="antispoof-threshold">{{ t("liveness.thresholdLabel") }}</label>
                      <UiHelp
                        :text="t('liveness.thresholdHelp')"
                        :label="t('ui.help')"
                      />
                    </div>
                    <UiSlider
                      id="antispoof-threshold"
                      v-model="settings.livenessThreshold"
                      v-bind="livenessThresholdRange"
                      :outside-range-label="t('liveness.thresholdSavedOutsideRange')"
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
                  <div class="setting-row">
                    <div class="setting-label">
                      <label id="resident-label">{{ t("ui.resident") }}</label
                      ><UiHelp
                        :text="t('ui.residentHelp')"
                        :label="t('ui.help')"
                      />
                    </div>
                    <UiSwitch
                      v-model="settings.resident"
                      :label="t('ui.resident')"
                      :disabled="busy || !info.admin"
                    />
                  </div>
                </section>
                <section class="settings-panel">
                  <div class="panel-head">
                    <h3>{{ t("ui.appearance") }}</h3>
                  </div>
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
                  @click="requestSaveSettings"
                  >{{ t("action.save") }}</UiButton
                >
              </div>
            </div>
          </template>
          <template v-else>
            <div class="page-toolbar">
              <div class="page-heading">
                <h2 id="diagnostics-title">{{ t("ui.nav.diagnostics") }}</h2>
              </div>
              <div class="toolbar-actions">
                <UiButton
                  icon="refresh"
                  :loading="diagnosticsLoading"
                  @click="diagnosticPoll.refresh"
                  >{{ t("ui.refresh") }}</UiButton
                >
                <UiButton
                  icon="download"
                  :disabled="!diagnostic"
                  @click="exportDiagnostics"
                  >{{ t("action.export") }}</UiButton
                >
              </div>
            </div>
            <div class="diag-status-line">
              <dl class="diag-status-bubbles">
                <div
                  v-for="status in diagnosticOverview.statuses"
                  :key="status.label"
                  class="diag-status-bubble"
                  :data-tone="status.tone"
                >
                  <dt>
                    <span class="diag-status-dot" aria-hidden="true"></span>
                    <span>{{ t(status.label) }}</span>
                  </dt>
                  <dd>{{ status.value }}</dd>
                </div>
              </dl>
              <dl class="diag-status-facts">
                <div>
                  <dt>{{ t("diag.model") }}</dt>
                  <dd>
                    <strong>{{ diagnosticOverview.model }}</strong>
                    <small
                      v-if="diagnosticOverview.modelDetail"
                      :class="{ 'state-warning': diagnosticOverview.modelWarning }"
                      >{{ diagnosticOverview.modelDetail }}</small
                    >
                  </dd>
                </div>
                <div>
                  <dt>{{ t("diag.faces") }}</dt>
                  <dd><strong>{{ diagnosticOverview.faces }}</strong></dd>
                </div>
              </dl>
            </div>
            <div class="diag-content">
              <section class="log-panel">
                <div class="panel-head">
                  <div class="log-panel-heading">
                    <h3>{{ t("ui.events") }}</h3>
                    <small
                      v-if="diagnosticsFailed || updatedTime"
                      :class="{ 'state-warning': diagnosticsFailed }"
                      :role="diagnosticsFailed ? 'status' : undefined"
                    >
                      {{
                        t(
                          diagnosticsFailed
                            ? updatedTime
                              ? "diag.stale"
                              : "diag.refreshFailed"
                            : "diag.updated",
                        )
                      }}<span v-if="updatedTime"> · {{ updatedTime }}</span>
                    </small>
                  </div>
                  <UiSegmented
                    v-model="logFilter"
                    :options="logFilterOptions"
                    :label="t('ui.logFilter')"
                  />
                </div>
                <div
                  class="log-viewer"
                  :class="{ 'is-empty': !logGroups.length }"
                  role="region"
                  :aria-label="t('ui.events')"
                  :aria-busy="diagnosticsLoading && !diagnostic"
                >
                  <p v-if="!logGroups.length" class="log-empty">
                    {{
                      t(
                        diagnostic
                          ? "ui.noEvents"
                          : diagnosticsFailed
                            ? "diag.loadFailed"
                            : "diag.loadingEvents",
                      )
                    }}
                  </p>
                  <section
                    v-for="group in logGroups"
                    :key="group.key"
                    class="log-day"
                    :aria-label="group.label"
                  >
                    <h4>{{ group.label }}</h4>
                    <div
                      v-for="entry in group.rows"
                      :key="entry.key"
                      class="log-entry"
                      :class="{
                        failure: entry.severity === 'error',
                        warning: entry.severity === 'warning',
                      }"
                    >
                      <time
                        :datetime="entry.timestamp"
                        :title="entry.fullTime"
                        >{{ entry.time }}</time
                      >
                      <div>
                        <strong>{{ entry.title }}</strong>
                        <p v-if="entry.reason">{{ entry.reason }}</p>
                      </div>
                    </div>
                  </section>
                </div>
              </section>
              <div class="maintenance">
                <section class="maintenance-row">
                  <div class="maintenance-label">
                    <h3>{{ t("deployment.title") }}</h3>
                    <UiHelp
                      :text="
                        t(
                          deploymentState?.trustedInstall === false
                            ? 'deployment.installRequired'
                            : 'deployment.description',
                        )
                      "
                      :label="t('ui.help')"
                    />
                  </div>
                  <span class="deployment-status" role="status">{{
                    t(deploymentStatusText)
                  }}</span>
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
                </section>
                <section class="maintenance-row">
                  <div class="maintenance-label">
                    <h3>{{ t("recovery.title") }}</h3>
                    <UiHelp
                      :text="t('recovery.description')"
                      :label="t('ui.help')"
                    />
                  </div>
                  <UiButton
                    icon="shield"
                    :disabled="
                      busy ||
                      recoveryDone ||
                      recoveryPending ||
                      deploymentPending
                    "
                    @click="openModal('recover')"
                    >{{
                      t(
                        recoveryDone ? "recovery.completed" : "recovery.action",
                      )
                    }}</UiButton
                  >
                </section>
              </div>
            </div>
          </template>
        </section>
      </Transition>
    </main>
    <UiDialog
      :class="{ 'about-dialog': modal?.kind === 'about' }"
      :open="dialogOpen"
      :busy="modalBusy"
      :title="modalTitle"
      :close-label="t('ui.close')"
      @request-close="dismiss"
      @opened="focusModal"
      @closed="finishDismiss"
    >
      <template v-if="modal?.kind === 'about'" #card>
        <AboutCard
          :open="dialogOpen && nativeVisible"
          :version="info.version"
          :t="t"
          @close="dismiss"
        />
      </template>
      <template v-if="modal && modal.kind !== 'about'">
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
        <p v-else-if="modal.kind === 'delete'">
          {{ t("ui.deleteHelp") }} <strong>“{{ modal.face.label }}”</strong>
        </p>
        <p v-else-if="modal.kind === 'deploy'">
          {{ t(modal.setup ? "setup.enableHelp" : "deployment.confirm") }}
        </p>
        <p v-else-if="modal.kind === 'importModel'">
          {{ t(modal.repair ? "model.repairPrompt" : "model.importPrompt") }}
        </p>
        <p v-else-if="modal.kind === 'switchModel'">{{ t("model.confirmSwitch") }}</p>
        <p v-else-if="modal.kind === 'recover'">{{ t("recovery.confirm") }}</p>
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
      <template v-if="modal && modal.kind !== 'about'" #actions>
        <UiButton autofocus :disabled="modalBusy" @click="dismiss">
          <span class="dialog-action-label">
            {{ t(modal.setup ? "setup.later" : "action.cancel") }}
          </span>
        </UiButton>
        <UiButton
          class="dialog-submit"
          :variant="['delete', 'recover'].includes(modal.kind) ? 'danger' : 'primary'"
          :loading="modalBusy"
          :disabled="
            (['recover', 'deploy'].includes(modal.kind) &&
              (recoveryPending || deploymentPending)) ||
            (modal.kind === 'rename' &&
              (!validFaceName(editName) || editName.trim() === modal.face.label))
          "
          @click="confirmModal"
        >
          <span class="dialog-action-label">
            {{
              modal.setup
                ? t(
                    modal.setup === "saved"
                      ? "setup.finishAndEnable"
                      : "setup.enableTitle",
                  )
                : t(
                    modal.kind === "rename"
                      ? "ui.saveName"
                      : modal.kind === "importModel"
                        ? "model.selectZip"
                        : modal.kind === "switchModel"
                          ? "action.save"
                          : modal.kind === "delete"
                            ? "action.delete"
                            : modal.kind === "deploy"
                              ? "deployment.action"
                              : modal.kind === "recover"
                                ? "recovery.action"
                                : "ui.confirm",
                  )
            }}
          </span>
        </UiButton>
      </template>
    </UiDialog>
  </div>
</template>
