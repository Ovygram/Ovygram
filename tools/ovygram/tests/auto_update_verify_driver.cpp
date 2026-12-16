#include "ovygram/auto_update_verify.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Require(bool cond, const char *msg) {
	if (!cond) {
		throw std::runtime_error(msg);
	}
}

void Require(bool cond, const std::string &msg) {
	if (!cond) {
		throw std::runtime_error(msg);
	}
}

} // namespace

int main(int argc, char **argv) {
	try {
		Require(argc == 4, "usage: test <manifest.json> <key_id> <pub_b64>");
		QFile f(QString::fromUtf8(argv[1]));
		Require(f.open(QIODevice::ReadOnly), "open manifest");
		const QByteArray raw = f.readAll();
		const std::vector<Ovygram::PinnedUpdateKey> keys = {{
			QString::fromUtf8(argv[2]),
			QByteArray::fromBase64(argv[3]),
		}};
		const QUrl url(QStringLiteral("https://api.ovygram.opik.net/v1/updates/manifest"));
		const QDateTime now = QDateTime::fromString(
			QStringLiteral("2026-11-27T00:00:00Z"),
			Qt::ISODate).toUTC();
		QString err;
		auto verified = Ovygram::ParseAndVerifyManifest(
			raw,
			QStringLiteral("win64"),
			url,
			now,
			keys,
			&err);
		Require(verified.has_value(), "verify failed: " + err.toStdString());

		// Tampered byte must fail verification.
		QByteArray tampered = raw;
		tampered.replace("52428800", "52428801");
		Require(
			!Ovygram::ParseAndVerifyManifest(
				tampered,
				QStringLiteral("win64"),
				url,
				now,
				keys,
				&err).has_value(),
			"tampered manifest accepted");

		// Wrong public key must fail verification.
		QByteArray wrongKey = keys.front().rawPublicKey;
		wrongKey[0] = char(wrongKey[0] ^ 0x01);
		const std::vector<Ovygram::PinnedUpdateKey> wrongKeys = {{
			keys.front().keyId,
			wrongKey,
		}};
		Require(
			!Ovygram::ParseAndVerifyManifest(
				raw,
				QStringLiteral("win64"),
				url,
				now,
				wrongKeys,
				&err).has_value(),
			"manifest accepted with wrong public key");

		// Expired manifest must fail.
		const QDateTime expiredNow = QDateTime::fromString(
			QStringLiteral("2026-12-10T00:00:00Z"),
			Qt::ISODate).toUTC();
		Require(
			!Ovygram::ParseAndVerifyManifest(
				raw,
				QStringLiteral("win64"),
				url,
				expiredNow,
				keys,
				&err).has_value(),
			"expired manifest accepted");

		// Channel selection from current 0.1.0-7.4.6 build #1.
		Ovygram::InstalledVersion cur{
			QStringLiteral("0.1.0"),
			7004006,
			1,
			QStringLiteral("0000"),
		};
		auto pickStable = Ovygram::SelectUpdateForChannel(
			*verified,
			Ovygram::UpdateChannel::Stable,
			cur);
		Require(pickStable && pickStable->build == 2, "stable should pick build 2");
		auto pickBeta = Ovygram::SelectUpdateForChannel(
			*verified,
			Ovygram::UpdateChannel::Beta,
			cur);
		Require(pickBeta && pickBeta->build == 3, "beta should pick build 3");
		auto pickCanary = Ovygram::SelectUpdateForChannel(
			*verified,
			Ovygram::UpdateChannel::Canary,
			cur);
		Require(pickCanary && pickCanary->build == 4, "canary should pick build 4");

		// Rollback protection: build #4 must not downgrade to stable build #2.
		Ovygram::InstalledVersion newer{
			QStringLiteral("0.1.1-beta.1"),
			7004006,
			4,
			QStringLiteral("3333cccc"),
		};
		Require(
			!Ovygram::SelectUpdateForChannel(
				*verified,
				Ovygram::UpdateChannel::Stable,
				newer).has_value(),
			"downgrade should be refused");
		Require(
			!Ovygram::SelectUpdateForChannel(
				*verified,
				Ovygram::UpdateChannel::Canary,
				newer).has_value(),
			"same commit/build should not re-update");

		// A higher Ovygram version must not install an older Telegram base.
		Ovygram::InstalledVersion stable751{
			QStringLiteral("0.1.0"),
			7005001,
			1,
			QStringLiteral("0000"),
		};
		Require(
			!Ovygram::SelectUpdateForChannel(
				*verified,
				Ovygram::UpdateChannel::Canary,
				stable751).has_value(),
			"Telegram base downgrade should be refused even for a higher Ovygram version");

		// URL allowlist checks.
		Require(
			Ovygram::IsAllowedDownloadUrl(
				QUrl(QStringLiteral("https://github.com/Ovygram/Ovygram/releases/download/x/y.zip")),
				url),
			"github allowed");
		Require(
			Ovygram::IsAllowedDownloadUrl(
				QUrl(QStringLiteral("https://objects.githubusercontent.com/file")),
				url),
			"gh objects allowed");
		Require(
			!Ovygram::IsAllowedDownloadUrl(
				QUrl(QStringLiteral("https://evil.example/pkg.zip")),
				url),
			"evil host rejected");
		Require(
			!Ovygram::IsAllowedDownloadUrl(
				QUrl(QStringLiteral("http://github.com/pkg.zip")),
				url),
			"plain http rejected");

		std::cout << "CPP_AUTO_UPDATE_VERIFY_OK\n";
		return 0;
	} catch (const std::exception &ex) {
		std::cerr << "CPP_AUTO_UPDATE_VERIFY_FAILED: " << ex.what() << "\n";
		return 1;
	}
}
