<script setup lang="ts">
import {
  ref,
  computed,
  watch,
  nextTick,
  onMounted,
  onBeforeUnmount,
} from "vue";
import { call, onSessionInvalidated } from "./bridge";
import { translate } from "./i18n";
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
  dialog = ref<HTMLDialogElement>(),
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
const renderedFrame = ref<any>({});
let pendingImageUrl = "",
  imageLoader: HTMLImageElement | null = null;
function setImage(bytes?: number[], metadata: any = {}) {
  if (imageLoader) {
    imageLoader.onload = null;
    imageLoader.onerror = null;
  }
  if (pendingImageUrl) URL.revokeObjectURL(pendingImageUrl);
  pendingImageUrl = "";
  if (!bytes?.length) {
    if (image.value) URL.revokeObjectURL(image.value);
    image.value = "";
    renderedFrame.value = {};
    return;
  }
  const url = URL.createObjectURL(
    new Blob([new Uint8Array(bytes)], { type: "image/jpeg" }),
  );
  pendingImageUrl = url;
  const loader = new Image();
  imageLoader = loader;
  loader.onload = () => {
    if (pendingImageUrl !== url) return;
    const previous = image.value;
    image.value = url;
    renderedFrame.value = metadata;
    pendingImageUrl = "";
    if (previous) URL.revokeObjectURL(previous);
  };
  loader.onerror = () => {
    URL.revokeObjectURL(url);
    if (pendingImageUrl === url) pendingImageUrl = "";
  };
  loader.src = url;
}
async function stopPreview(discard = true) {
  ++generation;
  clearTimeout(timer);
  const token = session.value;
  session.value = "";
  try {
    if (token) await call("previewCancel", { token });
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
    const result = await call<any>("previewPoll", { token: session.value });
    if (epoch !== generation) return;
    if (result.sequence !== lastSequence) {
      lastSequence = result.sequence;
      frame.value = result;
      if (result.preview) setImage(result.preview, result);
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
    timer = setTimeout(() => poll(epoch), 220);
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
  const result = await call<any>("previewStart");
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
  dialog.value?.showModal();
  if (kind === "rename") {
    nameInput.value?.focus();
    nameInput.value?.select();
  }
}
function backdropClick(event: MouseEvent) {
  if (event.target !== dialog.value || !dialog.value) return;
  const rect = dialog.value.getBoundingClientRect();
  if (
    event.clientX < rect.left ||
    event.clientX > rect.right ||
    event.clientY < rect.top ||
    event.clientY > rect.bottom
  )
    dismiss();
}
function dismiss() {
  if (modalBusy.value) return;
  dialog.value?.close();
  modal.value = null;
  modalError.value = "";
  modalOpener?.focus();
}
async function confirmModal() {
  if (busy.value || modalBusy.value || !modal.value) return;
  const item = modal.value;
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
    if (completed) showError(reason);
    else
      modalError.value = t(
        reason instanceof Error ? reason.message : String(reason),
      );
  } finally {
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
      <div class="brand-mark" aria-hidden="true"><i /><i /><i /><i /></div>
      <div class="brand">
        <h1>FaceLogin <span>Console</span></h1>
        <p>{{ t("ui.tagline") }}</p>
      </div>
      <button
        class="version"
        @click="openModal('about')"
        :aria-label="t('ui.about')"
      >
        {{ info.version }} <span>↗</span>
      </button>
    </header>
    <nav class="tabs" :aria-label="t('ui.navigation')">
      <button
        v-for="item in pages"
        :key="item"
        :class="{ active: page === item }"
        :aria-current="page === item ? 'page' : undefined"
        :disabled="busy"
        @click="navigate(item)"
      >
        {{ t("ui.nav." + item)
        }}<span v-if="item === 'faces' && faces.length" class="tab-count">{{
          faces.length
        }}</span></button
      ><span class="service-indicator"
        ><i :class="{ on: health }" />{{
          t(health ? "ui.connected" : "ui.offline")
        }}</span
      >
    </nav>
    <main>
      <div v-if="error" class="banner error" role="alert">
        <span>{{ error }}</span
        ><button @click="error = ''" :aria-label="t('ui.close')">×</button>
      </div>
      <div v-if="notice" class="banner success" role="status">
        <span>{{ notice }}</span
        ><button @click="notice = ''" :aria-label="t('ui.close')">×</button>
      </div>
      <div v-if="busy" class="operation" role="status">
        <span class="spinner" />{{ t("status.working") }}
      </div>
      <section v-if="page === 'enroll'" aria-labelledby="enroll-title">
        <div class="section-heading">
          <div>
            <p class="kicker">01 / ENROLLMENT</p>
            <h2 id="enroll-title">{{ t("ui.enrollTitle") }}</h2>
          </div>
          <span class="account-chip">{{ currentUser }}</span>
        </div>
        <div class="device-line">
          <span><i class="device-dot" />{{ cameraName }}</span
          ><span>{{
            t(
              settings.model === "antelopev2"
                ? "ui.modelAccurate"
                : "ui.modelStandard",
            )
          }}</span>
        </div>
        <div
          class="viewfinder"
          :class="{ live: running || frame.state === 'ready' }"
        >
          <img v-if="image" :src="image" :alt="t('enrollment.preview')" /><svg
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
            /></svg
          ><i class="corner tl" /><i class="corner tr" /><i
            class="corner bl"
          /><i class="corner br" />
          <div v-if="!image" class="viewfinder-placeholder">
            <div class="face-outline" aria-hidden="true">
              <div />
              <span />
            </div>
            <p>
              {{
                t(
                  frame.state === "preparing"
                    ? "ui.preparing"
                    : frame.state === "failed"
                      ? "ui.previewFailed"
                      : "ui.previewOff",
                )
              }}
            </p>
            <span>{{ t("ui.previewPrivacy") }}</span>
          </div>
          <div v-if="frame.state === 'preparing'" class="preview-loading">
            <span class="spinner" />{{ t(frame.status || "ui.preparing") }}
          </div>
          <span v-if="image" class="viewport-label">{{
            frame.state === "ready" ? "CAPTURE / REVIEW" : "CAMERA / LIVE"
          }}</span>
        </div>
        <div class="metric-strip">
          <span
            ><i :class="{ on: running && image }" /><small>LIVE</small
            >{{ t(running && image ? "ui.live" : "ui.standby") }}</span
          ><span
            ><small>RES</small
            >{{ frame.width ? `${frame.width} × ${frame.height}` : "—" }}</span
          ><span
            ><small>CHECK</small>{{ frame.accepted || 0 }} /
            {{ frame.target || 2 }}</span
          >
        </div>
        <div class="capture-status" aria-live="polite">
          <span
            class="status-pip"
            :class="{
              on: frame.state === 'ready' || frame.status === 'vision.ready',
            }"
          />
          <p>
            {{
              t(
                frame.state === "ready"
                  ? "ui.captureReady"
                  : frame.status || "ui.positionGuidance",
              )
            }}
          </p>
        </div>
        <div v-if="frame.state === 'capturing'" class="progress">
          <progress
            :max="frame.target || 2"
            :value="frame.accepted || 0"
          /><span
            >{{ t("ui.frameConfirmation") }} · {{ frame.accepted || 0 }} /
            {{ frame.target || 2 }}</span
          >
        </div>
        <div v-if="frame.state === 'ready'" class="review-panel">
          <label for="face-label">{{ t("face.label") }}</label
          ><input
            id="face-label"
            v-model="label"
            maxlength="80"
            :placeholder="t('ui.labelExample')"
          />
          <p class="help">{{ t("ui.passwordNative") }}</p>
          <div class="actions">
            <button :disabled="busy" @click="run(startPreview)">
              {{ t("ui.retake") }}</button
            ><button class="primary" :disabled="busy" @click="run(commit)">
              {{ t("action.verifySave") }} <span>→</span>
            </button>
          </div>
        </div>
        <div v-else class="actions capture-actions">
          <button
            v-if="running"
            :disabled="busy"
            @click="run(() => stopPreview())"
          >
            {{ t("ui.stopCamera") }}</button
          ><button
            v-if="!running"
            class="primary"
            :disabled="busy || !health?.modelReady || faces.length >= 10"
            @click="run(startPreview)"
          >
            {{ t(frame.state === "failed" ? "ui.retry" : "ui.openCamera") }}
            <span>→</span></button
          ><button
            v-else
            class="primary"
            :disabled="busy || frame.state !== 'preview'"
            @click="run(capture)"
          >
            {{ t("ui.startCapture") }} <span>→</span>
          </button>
        </div>
        <p v-if="faces.length >= 10" class="help" role="status">
          {{ t("ui.profileLimit") }}
        </p>
        <div v-if="!health?.modelReady" class="setup-note">
          <p>{{ t(health ? "ui.modelNeeded" : "service.unavailable") }}</p>
          <button
            class="text-button"
            @click="
              health
                ? navigate('settings')
                : run(async () => {
                    await refresh();
                    await refreshCameras();
                  })
            "
          >
            {{ t(health ? "ui.configureModel" : "ui.reconnect") }} →
          </button>
        </div>
        <div class="guidance">
          <span>i</span>
          <p>{{ t("ui.captureGuidance") }}</p>
        </div>
      </section>
      <section v-else-if="page === 'faces'" aria-labelledby="faces-title">
        <div class="section-heading">
          <div>
            <p class="kicker">02 / FACE LIBRARY</p>
            <h2 id="faces-title">{{ t("ui.facesTitle") }}</h2>
          </div>
          <span class="mono">{{ faces.length }} / 10</span>
        </div>
        <div class="library-summary">
          <div>
            <span class="label">{{ t("account.current") }}</span
            ><strong>{{ currentUser }}</strong>
          </div>
          <div>
            <span class="label">{{ t("ui.usableProfiles") }}</span
            ><strong
              >{{ compatibleCount }} <small>/ {{ faces.length }}</small></strong
            >
          </div>
          <button
            class="primary compact"
            :disabled="busy || faces.length >= 10"
            @click="navigate('enroll')"
          >
            + {{ t("action.enroll") }}
          </button>
        </div>
        <div v-if="!faces.length" class="empty-state">
          <div class="empty-symbol" aria-hidden="true">＋</div>
          <h3>{{ t("ui.noProfiles") }}</h3>
          <p>{{ t("face.empty") }}</p>
          <button class="primary compact" @click="navigate('enroll')">
            {{ t("ui.enrollFirst") }} →
          </button>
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
                  :class="face.compatible ? 'state-good' : 'state-warning'"
                  >{{
                    t(face.compatible ? "face.compatible" : "face.reenroll")
                  }}</span
                ><span class="separator">·</span
                >{{ displayDate(face.createdAt) }}
              </p>
            </div>
            <button
              class="text-button"
              :disabled="busy"
              @click="openModal('rename', { face })"
            >
              {{ t("ui.rename") }}</button
            ><button
              class="text-button danger-text"
              :disabled="busy"
              @click="openModal('delete', { face })"
            >
              {{ t("action.delete") }}
            </button>
          </article>
        </div>
        <div class="credential-row">
          <div>
            <h3>{{ t("ui.credentialTitle") }}</h3>
            <p>{{ t("ui.credentialHelp") }}</p>
          </div>
          <button
            :disabled="busy || !faces.length"
            @click="
              run(async () => {
                await call('password');
                notice = t('status.saved');
              })
            "
          >
            {{ t("ui.updatePassword") }}
          </button>
        </div>
      </section>
      <section v-else-if="page === 'settings'" aria-labelledby="settings-title">
        <div class="section-heading">
          <div>
            <p class="kicker">03 / CONFIGURATION</p>
            <h2 id="settings-title">{{ t("ui.settingsTitle") }}</h2>
          </div>
          <span class="badge">{{
            t(info.admin ? "ui.admin" : "ui.personal")
          }}</span>
        </div>
        <div v-if="!info.admin" class="permission-note">
          <span>{{ t("settings.admin") }}</span
          ><button
            :disabled="busy"
            @click="
              run(async () => {
                await call('admin');
              })
            "
          >
            {{ t("ui.openAdmin") }} ↗
          </button>
        </div>
        <fieldset :disabled="busy || !info.admin">
          <legend>{{ t("settings.camera") }}</legend>
          <div class="setting-row">
            <div>
              <label for="camera">{{ t("ui.cameraDevice") }}</label>
              <p>{{ t("ui.cameraHelp") }}</p>
            </div>
            <div class="inline-field">
              <select id="camera" v-model="settings.camera">
                <option value="">{{ t("camera.default") }}</option>
                <option
                  v-for="camera in cameras"
                  :key="camera.id"
                  :value="camera.id"
                >
                  {{ camera.name }}
                </option>
                <option
                  v-if="
                    settings.camera &&
                    !cameras.some((c) => c.id === settings.camera)
                  "
                  :value="settings.camera"
                >
                  {{ t("ui.deviceDisconnected") }}
                </option></select
              ><button
                class="icon-button"
                :aria-label="t('ui.refreshDevices')"
                @click="run(refreshCameras)"
              >
                ↻
              </button>
            </div>
          </div>
          <div class="setting-row">
            <div>
              <label for="rotation">{{ t("camera.rotation") }}</label>
              <p>{{ t("ui.rotationHelp") }}</p>
            </div>
            <select id="rotation" v-model="settings.rotation">
              <option
                v-for="angle in [0, 90, 180, 270]"
                :key="angle"
                :value="angle"
              >
                {{ angle }}°
              </option>
            </select>
          </div>
        </fieldset>
        <fieldset :disabled="busy || !info.admin">
          <legend>{{ t("model.title") }}</legend>
          <div class="model-options">
            <label
              v-for="id in ['buffalo_l', 'antelopev2']"
              :key="id"
              class="model-option"
              :class="{ selected: model === id }"
              ><input
                v-model="model"
                type="radio"
                :value="id"
                name="model"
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
                  {{ id === "buffalo_l" ? "ResNet50" : "ResNet100" }}</small
                ></span
              ><span
                v-if="health?.model === id && health?.modelReady"
                class="model-active"
                >{{ t("ui.activeModel") }}</span
              ></label
            >
          </div>
          <p class="help">{{ t("model.switchWarning") }}</p>
          <div class="actions">
            <button @click="run(importModel)">
              {{ t("ui.importModel") }} ↗</button
            ><button
              :disabled="model === health?.model && health?.modelReady"
              @click="openModal('model')"
            >
              {{ t("action.activate") }} →
            </button>
          </div>
        </fieldset>
        <fieldset :disabled="busy || !info.admin">
          <legend>{{ t("ui.authentication") }}</legend>
          <div class="setting-row">
            <div>
              <label for="liveness">{{ t("liveness.title") }}</label>
              <p>{{ t("ui.livenessHelp") }}</p>
            </div>
            <select id="liveness" v-model="settings.liveness">
              <option value="none">{{ t("liveness.none") }}</option>
              <option value="blink">{{ t("liveness.blink") }}</option>
              <option value="antispoof">{{ t("liveness.antispoof") }}</option>
            </select>
          </div>
          <p v-if="settings.liveness === 'none'" class="security-note">
            {{ t("liveness.notice") }}
          </p>
          <label class="toggle-row"
            ><span
              ><strong>{{ t("settings.coldBootAuto") }}</strong
              ><small>{{ t("ui.coldBootHelp") }}</small></span
            ><input
              v-model="settings.coldBootAuto"
              type="checkbox"
              role="switch"
          /></label>
        </fieldset>
        <fieldset>
          <legend>{{ t("ui.appearance") }}</legend>
          <div class="setting-row">
            <div>
              <label for="language">{{ t("settings.language") }}</label>
              <p>{{ t("ui.languageHelp") }}</p>
            </div>
            <select id="language" v-model="language">
              <option value="auto">{{ t("ui.followSystem") }}</option>
              <option value="zh-CN">简体中文</option>
              <option value="en-US">English</option>
              <option value="ko-KR">한국어</option>
            </select>
          </div>
        </fieldset>
        <div v-if="info.admin" class="save-bar">
          <span>{{ t(dirty ? "ui.unsaved" : "ui.settingsSaved") }}</span>
          <div class="save-actions">
            <button
              :disabled="busy || !dirty"
              @click="settings = JSON.parse(savedSettings)"
            >
              {{ t("ui.resetChanges") }}</button
            ><button
              class="primary"
              :disabled="busy || !dirty"
              @click="run(saveSettings)"
            >
              {{ t("action.save") }} →
            </button>
          </div>
        </div>
      </section>
      <section v-else aria-labelledby="diagnostics-title">
        <div class="section-heading">
          <div>
            <p class="kicker">04 / DIAGNOSTICS</p>
            <h2 id="diagnostics-title">{{ t("ui.diagnosticsTitle") }}</h2>
          </div>
          <button :disabled="busy" @click="run(loadDiagnostics)">
            ↻ {{ t("ui.runCheck") }}
          </button>
        </div>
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
          <span
            class="status-pip"
            :class="{ on: diagnostic.workerInferenceReady }"
          />
          <p>
            {{
              t(
                diagnostic.workerInferenceReady
                  ? "ui.inferenceChecked"
                  : "ui.checkIncomplete",
              )
            }}
          </p>
          <span v-if="diagnostic.cameraError" class="state-warning">{{
            t(diagnostic.cameraError)
          }}</span>
        </div>
        <div class="log-heading">
          <h3>{{ t("ui.events") }}</h3>
          <select v-model="logFilter" :aria-label="t('ui.logFilter')">
            <option value="all">{{ t("ui.allEvents") }}</option>
            <option value="errors">{{ t("ui.errorsOnly") }}</option>
          </select>
        </div>
        <div class="log-viewer" role="log" :aria-label="t('ui.events')">
          <p v-if="!filteredLogs.length" class="log-empty">
            {{ t(diagnostic ? "ui.noEvents" : "ui.checkPrompt") }}
          </p>
          <div
            v-for="(entry, index) in filteredLogs"
            :key="index"
            class="log-entry"
            :class="{ failure: isErrorEvent(entry) }"
          >
            <time>{{ entry.timestamp || "—" }}</time
            ><span class="log-source">BROKER</span>
            <div>
              <strong>{{ eventTitle(entry.event) }}</strong>
              <p v-if="entry.code">{{ t(entry.code) }}</p>
              <small v-if="typeof entry.status === 'number'"
                >NTSTATUS 0x{{
                  (entry.status >>> 0).toString(16).padStart(8, "0")
                }}
                / 0x{{
                  ((entry.substatus || 0) >>> 0).toString(16).padStart(8, "0")
                }}</small
              >
            </div>
          </div>
        </div>
        <div class="actions">
          <button :disabled="!diagnostic" @click="exportDiagnostics">
            {{ t("action.export") }} ↓
          </button>
        </div>
        <details v-if="diagnostic" class="technical">
          <summary>{{ t("ui.technicalDetails") }}</summary>
          <pre>{{ JSON.stringify(diagnostic, null, 2) }}</pre>
        </details>
        <div class="recovery-panel">
          <h3>{{ t("recovery.title") }}</h3>
          <p>{{ t("recovery.description") }}</p>
          <code>FaceLoginDeploy.exe recover</code>
        </div>
      </section>
    </main>
    <footer>
      <span><i />{{ t("ui.localProcessing") }}</span
      ><span>FACELOGIN · WINDOWS</span>
    </footer>
    <dialog
      aria-labelledby="modal-title"
      ref="dialog"
      class="modal"
      :aria-busy="modalBusy"
      @cancel.prevent="dismiss"
      @click="backdropClick"
    >
      <template v-if="modal"
        ><div class="modal-header">
          <p class="kicker">
            FACELOGIN / {{ modal.kind === "about" ? "ABOUT" : "CONFIRM" }}
          </p>
          <button
            class="icon-button"
            :disabled="modalBusy"
            @click="dismiss"
            :aria-label="t('ui.close')"
          >
            ×
          </button>
        </div>
        <template v-if="modal.kind === 'about'"
          ><div class="about-brand">
            <div class="brand-mark" aria-hidden="true">
              <i /><i /><i /><i />
            </div>
            <h2 id="modal-title">FaceLogin <span>Console</span></h2>
          </div>
          <p class="mono">{{ info.version }}</p>
          <p>{{ t("ui.aboutDescription") }}</p>
          <div class="about-details">
            <span>{{ t("ui.localProcessing") }}</span
            ><span>{{ t("privacy.noPhotos") }}</span>
          </div>
          <button class="primary full-width" @click="dismiss">
            {{ t("ui.close") }}
          </button></template
        ><template v-else
          ><h2 id="modal-title">{{ t("ui.modal." + modal.kind) }}</h2>
          <p v-if="modal.kind === 'rename'">{{ t("ui.renameHelp") }}</p>
          <p v-else-if="modal.kind === 'delete'">
            {{ t("ui.deleteHelp") }} <strong>“{{ modal.face.label }}”</strong>
          </p>
          <p v-else-if="modal.kind === 'model'">
            {{ t("model.switchWarning") }}
          </p>
          <p v-else>{{ t("ui.discardHelp") }}</p>
          <label
            v-if="modal.kind === 'rename'"
            for="rename-label"
            class="field-label"
            >{{ t("face.label") }}</label
          >
          <input
            id="rename-label"
            v-if="modal.kind === 'rename'"
            ref="nameInput"
            v-model="editName"
            maxlength="80"
            :aria-label="t('face.label')"
            :disabled="modalBusy"
            :aria-invalid="!!modalError"
            :aria-describedby="modalError ? 'modal-error' : undefined"
            @keydown.enter.prevent="confirmModal"
          />
          <p
            v-if="modalError"
            id="modal-error"
            class="modal-error"
            role="alert"
          >
            {{ modalError }}
          </p>
          <div class="actions">
            <button autofocus :disabled="modalBusy" @click="dismiss">
              {{ t("action.cancel") }}</button
            ><button
              :class="modal.kind === 'delete' ? 'danger' : 'primary'"
              :disabled="
                modalBusy ||
                (modal.kind === 'rename' &&
                  (!validFaceName(editName) ||
                    editName.trim() === modal.face.label))
              "
              @click="confirmModal"
            >
              <span v-if="modalBusy" class="spinner" />{{
                t(
                  modalBusy
                    ? "status.working"
                    : modal.kind === "delete"
                      ? "action.delete"
                      : "ui.confirm",
                )
              }}
            </button>
          </div></template
        ></template
      >
    </dialog>
  </div>
</template>
