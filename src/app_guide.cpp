// The guide: channel rows, the selected channel's programmes and their
// details, and channel logos.
#include <algorithm>
#include <ctime>

#include "app.h"
#include "app_internal.h"
#include "clock.h"
#include "format.h"

using namespace appdetail;
using namespace textfmt;

void App::RebuildChannelRows()
{
  channels_ = client_.GetChannels();
  channel_count_ = (int)channels_.size();

  // The same channel stays selected.
  if (selected_channel_id_)
    {
      for (size_t i = 0; i < channels_.size(); ++i)
	if (channels_[i].id == selected_channel_id_)
	  {
	    sel_channel_ = (int)i;
	    break;
	  }
    }
  sel_channel_ = std::clamp(sel_channel_, 0, std::max(0, channel_count_ - 1));
  selected_channel_id_ = channels_.empty() ? 0 : channels_[sel_channel_].id;

  const time_t now = (time_t)tvclock::Now();
  std::vector<ChannelRow> rows;
  rows.reserve(channels_.size());
  for (const HtspChannel& ch : channels_)
    {
      ChannelRow row;
      row.number = ch.number ? std::to_string(ch.number) : "";
      row.name = ch.name.empty() ? ("Channel " + std::to_string(ch.id)) : ch.name;

      const HtspClient::NowNext nn = client_.GetNowNext(ch.id);
      if (nn.has_now)
	{
	  row.has_now = true;
	  row.now_title = nn.now.title.empty() ? "Untitled programme" : nn.now.title;
	  row.now_time = FmtRange(nn.now.start, nn.now.stop);
	  int pct = 0;
	  if (nn.now.stop > nn.now.start)
	    pct = (int)(100 * (now - nn.now.start) / (nn.now.stop - nn.now.start));
	  row.progress_style = std::to_string(std::clamp(pct, 0, 100)) + "%";
	}
      else
	{
	  row.now_title = "No programme information";
	  row.progress_style = "0%";
	}
      row.playing = bind_watching_ && ch.id == playing_channel_id_;
      row.icon = IconDecorator(ch.id);
      rows.push_back(std::move(row));
    }

  // Redrawn only when something shows differently: during the first sync
  // this runs for every frame's worth of guide data.
  if (rows != channel_rows_)
    {
      channel_rows_ = std::move(rows);
      model_.DirtyVariable("channels");
    }
  model_.DirtyVariable("channel_count");
  model_.DirtyVariable("sel_channel");
}

void App::RebuildEpgRows()
{
  // The programme selected stays so as the list moves on (the one on now
  // ending drops off the top).
  const uint32_t selected_event =
    sel_epg_ >= 0 && sel_epg_ < (int)epg_events_.size() ? epg_events_[sel_epg_].id : 0;
  std::vector<EpgRow> rows;
  epg_events_.clear();
  bind_epg_channel_.clear();
  bind_epg_icon_ = "none";

  if (sel_channel_ >= 0 && sel_channel_ < (int)channels_.size())
    {
      const HtspChannel& ch = channels_[sel_channel_];
      selected_channel_id_ = ch.id;
      bind_epg_channel_ = ch.name;
      bind_epg_icon_ = IconDecorator(ch.id);
      epg_events_ = client_.GetChannelEvents(ch.id, kMaxEpgRows);
    }

  const time_t now = (time_t)tvclock::Now();
  std::string last_day;
  for (const HtspEvent& ev : epg_events_)
    {
      EpgRow row;
      row.time = FmtRange(ev.start, ev.stop);
      row.title = ev.title.empty() ? "Untitled programme" : ev.title;
      row.now = (ev.start <= now && now < ev.stop);

      HtspDvrEntry entry;
      if (client_.GetDvrEntryForEvent(ev.id, &entry) && entry.IsPending())
	{
	  row.recording = true;
	  row.rec = entry.IsRecording() ? "REC" : "SCHEDULED";
	}

      if (!row.now)
	{
	  // The day, where it changes; what is on now has NOW instead.
	  std::string day = FmtDay(ev.start);
	  if (day != last_day)
	    {
	      row.day = day;
	      last_day = day;
	    }
	}
      rows.push_back(std::move(row));
    }

  for (size_t i = 0; i < epg_events_.size(); i++)
    if (selected_event && epg_events_[i].id == selected_event)
      sel_epg_ = (int)i;
  sel_epg_ = std::clamp(sel_epg_, 0, std::max(0, (int)rows.size() - 1));

  if (rows != epg_rows_)
    {
      epg_rows_ = std::move(rows);
      model_.DirtyVariable("epg");
    }
  model_.DirtyVariable("epg_channel");
  model_.DirtyVariable("epg_icon");
  model_.DirtyVariable("sel_epg");
}

void App::RebuildDetail()
{
  bind_detail_title_.clear();
  bind_detail_meta_.clear();
  bind_detail_desc_.clear();
  bind_detail_rec_.clear();

  const HtspEvent* ev = nullptr;
  if (zone_ == Zone::Epg && sel_epg_ >= 0 && sel_epg_ < (int)epg_events_.size())
    ev = &epg_events_[sel_epg_];
  else if (!epg_events_.empty())
    ev = &epg_events_[0]; // in the channel list: what is on

  if (ev)
    {
      bind_detail_title_ = ev->title.empty() ? "Untitled programme" : ev->title;

      bind_detail_meta_ = FmtDay(ev->start) + "  ·  " + FmtRange(ev->start, ev->stop) +
			  "  ·  " + FmtDuration(ev->start, ev->stop);
      const std::string episode = FmtEpisode(ev->season, ev->episode);
      if (!episode.empty())
	bind_detail_meta_ += "  ·  " + episode;

      bind_detail_desc_ = Synopsis(ev->title, ev->subtitle, ev->description, ev->summary);
      if (bind_detail_desc_.empty())
	bind_detail_desc_ = "No description available.";

      HtspDvrEntry entry;
      if (client_.GetDvrEntryForEvent(ev->id, &entry))
	{
	  if (entry.IsRecording())
	    bind_detail_rec_ = "Recording now";
	  else if (entry.IsScheduled())
	    bind_detail_rec_ = "Recording scheduled";
	  else if (entry.IsFinished())
	    bind_detail_rec_ = "Recorded";
	}
    }
  else if (view_ == View::Main)
    {
      bind_detail_title_ = client_.SyncCompleted() ? "No guide data" : "Loading guide...";
      bind_detail_desc_ = client_.SyncCompleted()
	? "This channel has no programme information."
	: "Fetching channels and programme guide from the server.";
    }

  model_.DirtyVariable("detail_title");
  model_.DirtyVariable("detail_meta");
  model_.DirtyVariable("detail_desc");
  model_.DirtyVariable("detail_rec");
}

// ---------------------------------------------------------------------------
// Channel logos
// ---------------------------------------------------------------------------

Rml::String App::IconDecorator(uint32_t channel_id)
{
  for (const HtspChannel& ch : channels_)
    if (ch.id == channel_id)
      {
	const std::string path = icons_.Path(ch.icon);
	// Quoted for spaces and parentheses; "contain" crops no logo.
	return path.empty() ? Rml::String("none")
			    : Rml::String("image(\"" + path + "\" contain)");
      }
  return "none";
}

void App::ApplyIcons()
{
  seen_icons_ = icons_.Generation();
  bool changed = false;
  for (size_t i = 0; i < channel_rows_.size() && i < channels_.size(); i++)
    {
      const Rml::String icon = IconDecorator(channels_[i].id);
      changed |= channel_rows_[i].icon != icon;
      channel_rows_[i].icon = icon;
    }
  if (changed)
    model_.DirtyVariable("channels");
  changed = false;
  for (size_t i = 0; i < rec_rows_.size() && i < recordings_.size(); i++)
    {
      const Rml::String icon = IconDecorator(recordings_[i].channel_id);
      changed |= rec_rows_[i].icon != icon;
      rec_rows_[i].icon = icon;
    }
  if (changed)
    model_.DirtyVariable("recordings");
  if (sel_channel_ >= 0 && sel_channel_ < (int)channels_.size())
    {
      Set(bind_epg_icon_, IconDecorator(channels_[sel_channel_].id), "epg_icon");
    }
  if (bind_watching_)
    UpdateWatchOverlay();
}
