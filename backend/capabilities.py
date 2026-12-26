"""Host/executor eligibility and the observed UXP capability flags."""
from dataclasses import dataclass

from . import gradient_map
from .photoshop_version import version_tuple
from .plugins import version


UXP_PROTOCOL = (0, 3)


def _known_version(parser, value):
    try:
        return parser(value)
    except ValueError:
        return None


def compatible_executor(value):
    executor = _known_version(version, value)
    return executor is not None and executor[:2] == UXP_PROTOCOL


@dataclass(frozen=True, slots=True)
class UxpCapabilities:
    host: tuple[int, int, int] | None
    executor: tuple[int, int, int] | None
    redraw_reported: bool | None
    legacy_preview_reported: bool
    extended_labels_reported: bool
    imaging_get_pixels: bool
    gradient_map_commit_reported: bool = False
    native_gradient_view_reported: bool = False

    @classmethod
    def _from_signals(cls, value, executor_field):
        redraw = value.get('document_redraw_available')
        return cls(
            _known_version(version_tuple, value.get('photoshop_version')),
            _known_version(version, value.get(executor_field)),
            redraw if type(redraw) is bool else None,
            value.get('legacy_preview_available') is True,
            value.get('extended_label_colors') is True,
            value.get('layer_preview_available') is True,
            value.get('gradient_map_commit_available') is True,
            value.get('native_gradient_view_available') is True,
        )

    @classmethod
    def from_heartbeat(cls, heartbeat):
        return cls._from_signals(heartbeat, 'probe_version')

    @classmethod
    def from_status(cls, status):
        return cls._from_signals(status, 'uxp_version')

    def _executor_at_least(self, minimum):
        return self.executor is not None and self.executor >= minimum

    @property
    def host_supported(self):
        # The caller has already observed a Photoshop plug-in session.
        # Its version string is optional metadata.
        return True

    @property
    def redraw_document(self):
        return self.redraw_reported is True

    @property
    def legacy_preview(self):
        return (self.redraw_reported is False and self.legacy_preview_reported
                and self._executor_at_least((0, 3, 32)) and self.executor[:2] == UXP_PROTOCOL)

    @property
    def extended_label_executor(self):
        return self._executor_at_least((0, 3, 79))

    @property
    def extended_label_colors(self):
        return self.extended_label_executor and self.extended_labels_reported

    @property
    def native_gradient_view(self):
        if not self.legacy_preview:
            return False
        if self._executor_at_least((0, 3, 276)):
            return self.native_gradient_view_reported
        # Older executors predate the capability bit. 0.3.274 added
        # standalone-only hosts, so it cannot establish the native route.
        return self._executor_at_least((0, 3, 220)) and self.executor != (0, 3, 274)

    @property
    def gradient_view(self):
        return self._executor_at_least((0, 3, 110))

    @property
    def gradient_map_commit(self):
        return (self._executor_at_least(gradient_map.MIN_EXECUTOR) and
                self.gradient_map_commit_reported)

    @property
    def layer_pixel_preview_protocol(self):
        return self._executor_at_least((0, 3, 70))

    def public_status(self, *, ready):
        # Readiness comes from the current transport and execution setting.
        active = ready and self.executor is not None and self.executor[:2] == UXP_PROTOCOL
        return {
            'host_supported': self.host_supported if ready or self.host is not None else None,
            'redraw_document': active and self.redraw_document,
            'legacy_preview': active and self.legacy_preview,
            'extended_label_colors': active and self.extended_label_colors,
            'gradient_view': active and self.gradient_view,
            'gradient_map_commit': active and self.gradient_map_commit,
            'imaging_get_pixels': active and self.imaging_get_pixels,
            'layer_pixel_preview': active and self.imaging_get_pixels and self.layer_pixel_preview_protocol,
        }


def legacy_preview_available(heartbeat):
    return UxpCapabilities.from_heartbeat(heartbeat).legacy_preview
